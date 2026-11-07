#!/usr/bin/env python3
"""Render the official P004 run's own per-criterion report.

Reads only artifacts produced by the gate job (validation, manifest, inventory)
and the frozen contract. It never changes a verdict and never queries GitHub; it
exists so the official run carries a readable criterion table beside the raw
validator JSON.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys


def load(path: Path):
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError, UnicodeError):
        return None
    return value if isinstance(value, (dict, list)) else None


def as_int(value):
    return value if type(value) is int else None


def assertion(job: dict, key: str):
    for item in job.get("assertions") or []:
        if isinstance(item, dict) and item.get("id") == key:
            return item.get("actual")
    return None


def source_job(manifest: dict) -> dict:
    for job in manifest.get("jobs") or []:
        if isinstance(job, dict) and job.get("role") == "source":
            return job
    return {}


def criterion(name: str, required, observed, verdict: str, detail: str) -> dict:
    return {"criterion": name, "required": required, "observed": observed,
            "verdict": verdict, "detail": detail}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--validation", type=Path, required=True)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--inventory", type=Path, required=True)
    parser.add_argument("--contract", type=Path, required=True)
    parser.add_argument("--output-json", type=Path, required=True)
    parser.add_argument("--output-markdown", type=Path, required=True)
    parser.add_argument("--repository", required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--publication", required=True)
    parser.add_argument("--run-id", required=True)
    parser.add_argument("--run-attempt", required=True)
    parser.add_argument("--job", required=True)
    args = parser.parse_args(argv)

    validation = load(args.validation) or {}
    manifest = load(args.manifest) or {}
    inventory = load(args.inventory) or {}
    contract = load(args.contract) or {}
    criteria: list[dict] = []

    inv_status = inventory.get("status")
    inv_verdict = "PASS" if inv_status == "EVIDENCE_INVENTORY_VERIFIED" else "FAIL"
    criteria.append(criterion(
        "artifact-inventory", "EVIDENCE_INVENTORY_VERIFIED", inv_status, inv_verdict,
        f"inventory schema={inventory.get('schema')} phase_verdict={inventory.get('phase_verdict')}"))

    stages = inventory.get("artifacts") if isinstance(inventory.get("artifacts"), list) else []
    roles = sorted(stage.get("role") for stage in stages
                   if isinstance(stage, dict) and isinstance(stage.get("role"), str))
    required_roles = list(contract.get("required_jobs") or [])
    criteria.append(criterion(
        "required-stage-roles", required_roles, roles,
        "PASS" if roles == sorted(required_roles) else "FAIL",
        f"uploaded stage directories={len(stages)}"))

    github = [check for check in validation.get("github_checks") or []
              if isinstance(check, dict) and check.get("phase") == "P004"]
    github_ok = bool(github) and all(check.get("ok") is True for check in github)
    criteria.append(criterion(
        "hosted-producer-jobs", "five successful named jobs in this exact run",
        [{"run_id": check.get("run_id"), "ok": check.get("ok"), "detail": check.get("detail")}
         for check in github], "PASS" if github_ok else "FAIL",
        "authenticated through the Actions API by check_gates.py"))

    job = source_job(manifest)
    floors = contract.get("minimum_source_suite_counts") or {}
    suite_rows = []
    suite_ok = True
    for suite in ("baseline", "submodules", "build", "harness", "evidence"):
        measured = as_int(assertion(job, f"{suite}-discovered-executed"))
        passed = as_int(assertion(job, f"{suite}-passed"))
        floor = as_int(floors.get(suite))
        met = (measured is not None and passed is not None and floor is not None
               and measured == passed and measured >= floor)
        suite_ok = suite_ok and met
        delta = None if measured is None or floor is None else measured - floor
        reason = ("no drop; discovered == executed == passed"
                  if delta is not None and delta >= 0
                  else "below frozen floor" if delta is not None else "not measured")
        suite_rows.append({"suite": suite, "floor": floor, "measured": measured,
                           "passed": passed, "delta": delta, "reason": reason})
    criteria.append(criterion(
        "source-suite-floors", dict(floors),
        {row["suite"]: row["measured"] for row in suite_rows},
        "PASS" if suite_ok else "FAIL",
        f"source job aggregate discovered={job.get('discovered')} executed={job.get('executed')}"))

    total_floor = as_int((contract.get("minimum_job_counts") or {}).get("source"))
    total_measured = as_int(job.get("discovered"))
    criteria.append(criterion(
        "source-total-floor", total_floor, total_measured,
        "PASS" if total_floor is not None and total_measured is not None
        and total_measured >= total_floor else "FAIL",
        "aggregate source job discovery count"))

    faults = manifest.get("fault_matrix") if isinstance(manifest.get("fault_matrix"), list) else []
    required_faults = list(contract.get("required_faults") or [])
    names = sorted(item.get("id", item.get("case")) for item in faults
                   if isinstance(item, dict)
                   and isinstance(item.get("id", item.get("case")), str))
    criteria.append(criterion(
        "frozen-fault-matrix", required_faults, names,
        "PASS" if names == sorted(required_faults) else "FAIL",
        f"fault cases={len(faults)} control={bool(manifest.get('fault_control'))}"))

    equivalences = [text for text in (validation.get("blockers") or []) + (validation.get("failures") or [])
                    if isinstance(text, str) and text.startswith("source-equivalence:")]
    criteria.append(criterion(
        "source-equivalence-a-to-b",
        "docs-only B proves the tested source tree is unchanged",
        "blocked" if equivalences else "verified",
        "FAIL" if equivalences else "PASS",
        "; ".join(equivalences) if equivalences else "no source-equivalence finding"))

    predecessors = manifest.get("predecessors") if isinstance(manifest.get("predecessors"), list) else []
    pred_rows = [{"phase": item.get("phase"), "status": item.get("status"),
                  "run_id": item.get("run_id"), "workflow_path": item.get("workflow_path"),
                  "reviewer": item.get("reviewer")}
                 for item in predecessors if isinstance(item, dict)]
    pred_ok = ([item.get("phase") for item in predecessors if isinstance(item, dict)] == ["P001", "P002", "P003"]
               and all(item.get("status") == "PASS" for item in predecessors if isinstance(item, dict)))
    criteria.append(criterion(
        "exact-source-predecessors", "ordered P001,P002,P003 PASS at this commit",
        pred_rows, "PASS" if pred_ok else "BLOCKED",
        "review records generated by p004_generate_predecessors.py from hosted runs"))

    status = validation.get("status")
    acceptance = validation.get("phase_acceptance")
    criteria.append(criterion(
        "gate-validator", "PASS", status,
        "PASS" if status == "PASS" else "FAIL",
        f"phase_acceptance={acceptance}; checked_file_count={validation.get('checked_file_count')}"))

    overall = "PASS" if status == "PASS" and all(row["verdict"] == "PASS" for row in criteria) else "FAIL"
    if status == "BLOCKED":
        overall = "BLOCKED"
    report = {
        "schema": "darling.p004.official-run-report.v1",
        "phase": "P004",
        "repository": args.repository,
        "tested_source_commit": args.commit,
        "publication_commit": args.publication,
        "github_run_id": as_int(args.run_id) or args.run_id,
        "github_run_attempt": as_int(args.run_attempt) or args.run_attempt,
        "gate_job": args.job,
        "gate_status": status,
        "phase_acceptance": acceptance,
        "overall": overall,
        "criteria": criteria,
        "suite_floors": suite_rows,
        "validator_failures": validation.get("failures") or [],
        "validator_blockers": validation.get("blockers") or [],
        "note": "Read from this run's own artifacts. A PASS is pipeline acceptance of the synthetic P004 gate, not a Logic Pro claim and not an independent human review.",
    }
    args.output_json.parent.mkdir(parents=True, exist_ok=True)
    args.output_json.write_text(json.dumps(report, sort_keys=True, indent=2) + "\n",
                                encoding="utf-8", newline="\n")

    lines = [
        "# P004 official gate report",
        "",
        f"- Repository: `{args.repository}`",
        f"- Tested source: `{args.commit}`",
        f"- Publication: `{args.publication}`",
        f"- Run: `{args.run_id}` attempt `{args.run_attempt}`",
        f"- Gate job: `{args.job}`",
        f"- Gate status: **{status}**",
        f"- Phase acceptance: **{acceptance}**",
        f"- Overall: **{overall}**",
        "",
        "## Criteria",
        "",
        "| Criterion | Verdict | Required | Observed | Detail |",
        "| --- | --- | --- | --- | --- |",
    ]
    for row in criteria:
        lines.append("| {} | {} | {} | {} | {} |".format(
            row["criterion"], row["verdict"],
            str(row["required"]).replace("|", "\\|"),
            str(row["observed"]).replace("|", "\\|"),
            row["detail"].replace("|", "\\|")))
    lines += [
        "",
        "## Suite floors (frozen vs official job)",
        "",
        "| Suite | Frozen floor | Measured | Passed | Delta | Reason |",
        "| --- | ---: | ---: | ---: | ---: | --- |",
    ]
    for row in suite_rows:
        lines.append(f"| {row['suite']} | {row['floor']} | {row['measured']} | {row['passed']} | {row['delta']} | {row['reason']} |")
    lines.append(f"| **source total** | {total_floor} | {total_measured} | - | "
                 f"{None if total_floor is None or total_measured is None else total_measured - total_floor} | aggregate discovered |")
    lines.append("")
    if report["validator_failures"] or report["validator_blockers"]:
        lines.append("## Validator findings")
        lines.append("")
        for item in report["validator_failures"]:
            lines.append(f"- FAIL: {item}")
        for item in report["validator_blockers"]:
            lines.append(f"- BLOCKED: {item}")
        lines.append("")
    lines.append("A gate PASS is acceptance of the synthetic P004 contract; it is not a Logic Pro claim and not an independent human review.")
    lines.append("")
    args.output_markdown.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
