#!/usr/bin/env python3
"""P005 gate controls: the real record is BLOCKED, and tampering is rejected."""

from __future__ import annotations

import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
CHECKER = ROOT / "tools/compat/logic-pro/check_p005.py"
DOCS = ROOT / "docs/compat/logic-pro"
INSPECTOR = ROOT / "tools/compat/logic-pro/inspect_logic_bundle.py"


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def dump(path: Path, value: dict) -> None:
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n", encoding="utf-8")


class GateControl(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="p005-gate-"))
        self.docs = self.tmp / "docs/compat/logic-pro"
        shutil.copytree(DOCS, self.docs)
        tools = self.tmp / "tools/compat/logic-pro"
        tools.mkdir(parents=True)
        shutil.copy2(INSPECTOR, tools / "inspect_logic_bundle.py")

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_gate(self, contract: Path | None = None) -> tuple[int, dict]:
        contract = contract or self.docs / "gates-p005.json"
        out = self.tmp / "report.json"
        markdown = self.tmp / "report.md"
        command = [
            sys.executable, "-B", str(CHECKER),
            "--root", str(self.tmp),
            "--contract", str(contract),
            "--expected-contract-sha256", sha(contract),
            "--expected-checker-sha256", sha(CHECKER),
            "--commit", "a" * 40,
            "--publication", "a" * 40,
            "--output-json", str(out),
            "--output-markdown", str(markdown),
        ]
        process = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.assertTrue(out.is_file(), process.stderr)
        self.assertTrue(markdown.is_file(), process.stderr)
        return process.returncode, load(out)

    @staticmethod
    def verdicts(report: dict) -> dict[str, str]:
        return {row["id"]: row["verdict"] for row in report["criteria"]}

    def test_real_record_is_blocked_only_by_the_missing_reference_launch(self) -> None:
        code, report = self.run_gate()
        self.assertEqual(code, 3)
        self.assertEqual(report["summary"]["status"], "BLOCKED")
        self.assertEqual(report["phase_acceptance"], "BLOCKED")
        self.assertEqual(self.verdicts(report), {
            "target-identity": "PASS",
            "macho-inventory": "PASS",
            "newest-eligible": "PASS",
            "reference-intel-launch": "BLOCKED",
            "channel-os-architecture-reconciliation": "PASS",
            "arm-provisional": "PASS",
            "p004-preserved": "PASS",
            "gate-self-integrity": "PASS",
        })
        self.assertEqual(len(report["blockers"]), 1)

    def test_tampered_predecessor_acceptance_is_rejected(self) -> None:
        path = self.docs / "evidence/P004/acceptance-20261107.json"
        value = load(path)
        value["gate_result"]["status"] = "FAIL"
        dump(path, value)
        code, report = self.run_gate()
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["p004-preserved"], "FAIL")

    def test_mutated_floor_is_rejected(self) -> None:
        path = self.docs / "gates.json"
        value = load(path)
        value["minimum_source_suite_counts"]["baseline"] = 173
        dump(path, value)
        code, report = self.run_gate()
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["p004-preserved"], "FAIL")

    def test_mutated_source_total_is_rejected(self) -> None:
        path = self.docs / "gates.json"
        value = load(path)
        value["minimum_job_counts"]["source"] = 671
        dump(path, value)
        code, report = self.run_gate()
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["p004-preserved"], "FAIL")

    def test_reference_record_cannot_be_upgraded_without_real_hashes(self) -> None:
        path = self.docs / "evidence/P005/reference-launch.json"
        value = load(path)
        value["status"] = "PASS"
        dump(path, value)
        code, report = self.run_gate()
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["reference-intel-launch"], "FAIL")

    def test_tampered_target_hash_is_rejected(self) -> None:
        path = self.docs / "targets.json"
        value = load(path)
        value["selected"]["artifact"]["sha256"] = "0" * 64
        dump(path, value)
        code, report = self.run_gate()
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["target-identity"], "FAIL")

    def test_missing_mach_o_item_is_rejected(self) -> None:
        path = self.docs / "evidence/P005/macho-inventory.json"
        value = load(path)
        value["mach_o"].pop()
        dump(path, value)
        code, report = self.run_gate()
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["macho-inventory"], "FAIL")

    def test_missing_stage_artifact_is_rejected(self) -> None:
        (self.docs / "evidence/P005/arm-provisional.json").unlink()
        code, report = self.run_gate()
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["arm-provisional"], "FAIL")

    def test_renumbered_criterion_is_rejected(self) -> None:
        contract = self.docs / "gates-p005.json"
        value = load(contract)
        value["criteria"] = value["criteria"][:-1]
        dump(contract, value)
        code, report = self.run_gate(contract)
        self.assertEqual(code, 1)
        self.assertEqual(self.verdicts(report)["gate-self-integrity"], "FAIL")


if __name__ == "__main__":
    unittest.main(verbosity=2)
