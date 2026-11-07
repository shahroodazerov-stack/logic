#!/usr/bin/env python3
"""Validate P004's named accepted publication instead of a moving HEAD.

P004's acceptance is bound to commit A (the tested implementation) and commit B
(the documentation-only evidence publication). Later commits legitimately move
`main`; a P004 job that demands HEAD == B converts every later landing into a
red herring. This verifier keeps the fail-closed part and drops the moving
target:

* the acceptance record in the tree must hash to a SHA-256 anchored in CI (the
  record may not name its own accepted pair with no outside anchor);
* the record must name the exact A/B pair the workflow anchors;
* the accepted A -> B source-equivalence proof must still re-prove from the two
  immutable commits;
* B must be an ancestor of the validated head (no history rewrite);
* every P004 evidence file present at B and the frozen P004 contract must be
  byte-identical at the head, and the frozen floors must equal the accepted
  values.

It never reports P004 PASS at a head. It reports `ACCEPTED_AT_PUBLICATION`,
which is a non-failure for the historical record, not a re-acceptance.

`self-test` exercises the same verify() surface against three locally built
mutant commits (evidence bytes, acceptance anchor, frozen contract) and fails
unless each mutant is rejected. Mutants are commit-tree objects only; no ref,
index or working-tree file is touched.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import p004_source_equivalence as seq


EVIDENCE_PREFIX = "docs/compat/logic-pro/evidence/P004/"
ACCEPTANCE_DEFAULT = EVIDENCE_PREFIX + "acceptance-20261107.json"
CONTRACT_PATH = "docs/compat/logic-pro/gates.json"
SCHEMA = "darling.p004.accepted-publication.v1"
CONTROL_SCHEMA = "darling.p004.accepted-publication-negative-controls.v1"
CRITERIA = [
    "artifact-inventory",
    "required-stage-roles",
    "hosted-producer-jobs",
    "source-suite-floors",
    "source-total-floor",
    "frozen-fault-matrix",
    "source-equivalence-a-to-b",
    "exact-source-predecessors",
    "gate-validator",
]
SUITE_FLOORS = {
    "baseline": 174,
    "submodules": 115,
    "build": 224,
    "harness": 110,
    "evidence": 49,
}
SOURCE_TOTAL = 672
MIN_EVIDENCE_FILES = 10
SHA256_RE = re.compile(r"[0-9a-f]{64}\Z")


class Failure(ValueError):
    pass


def require(condition: object, message: str) -> None:
    if not condition:
        raise Failure(message)


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def blob_at(repo: Path, commit: str, path: str) -> bytes:
    entries = seq.tree_entries(repo, commit)
    entry = entries.get(path.encode("utf-8"))
    if entry is None:
        raise Failure(f"{path} is missing at {commit}")
    mode, kind, oid = entry
    if mode != "100644" or kind != "blob":
        raise Failure(f"{path} at {commit} is not an ordinary regular file")
    return seq.git(repo, "cat-file", "blob", oid)[1]


def check_ancestor(repo: Path, older: str, newer: str, label: str) -> None:
    shallow = seq.git(repo, "rev-parse", "--is-shallow-repository")[1].strip()
    require(shallow == b"false",
            f"repository is shallow ({shallow.decode('ascii', 'replace')}); "
            f"{label} cannot be proven")
    code, _ = seq.git(repo, "merge-base", "--is-ancestor", older, newer,
                      accepted=(0, 1))
    require(code == 0, f"{label}: {older} is not an ancestor of {newer}")


def parse_acceptance(repo: Path, head: str, acceptance_path: str,
                     expected_sha256: str, expected_source: str,
                     expected_publication: str, repository: str) -> tuple[dict, bytes]:
    raw = blob_at(repo, head, acceptance_path)
    actual = sha256(raw)
    require(actual == expected_sha256,
            f"acceptance record SHA-256 {actual} != CI-anchored {expected_sha256}")
    record = seq.strict_json(raw)

    require(record.get("schema") == "darling.p004.acceptance.v1",
            "acceptance schema is not darling.p004.acceptance.v1")
    require(record.get("phase") == "P004", "acceptance phase is not P004")
    require(record.get("status") == "PASSED", "acceptance status is not PASSED")
    require(record.get("tested_source_commit") == expected_source,
            "acceptance does not name the anchored tested source")
    require(record.get("publication_commit") == expected_publication,
            "acceptance does not name the anchored publication")
    if repository:
        require(record.get("repository") == repository,
                f"acceptance repository {record.get('repository')!r} != {repository!r}")

    run = record.get("gate_run")
    require(isinstance(run, dict), "acceptance gate_run is missing")
    require(run.get("head_sha") == expected_publication,
            "acceptance gate_run head_sha is not the accepted publication")
    require(run.get("event") == "push", "acceptance gate_run is not a push")
    require(run.get("head_branch") == "main", "acceptance gate_run is not on main")
    require(run.get("conclusion") == "success",
            "acceptance gate_run did not conclude success")
    require(run.get("workflow_path") == ".github/workflows/compat.yml",
            "acceptance gate_run is not compat.yml")
    require(isinstance(run.get("run_id"), int) and run["run_id"] > 0,
            "acceptance run_id is invalid")
    require(isinstance(run.get("gate_job_id"), int) and run["gate_job_id"] > 0,
            "acceptance gate_job_id is invalid")

    result = record.get("gate_result")
    require(isinstance(result, dict), "acceptance gate_result is missing")
    require(result.get("status") == "PASS", "acceptance gate_result is not PASS")
    require(result.get("failures") == [], "acceptance gate_result records failures")
    require(result.get("blockers") == [], "acceptance gate_result records blockers")
    require(result.get("criteria") == CRITERIA,
            "acceptance gate_result criteria changed")
    require(result.get("all_criteria_verdict") == "PASS",
            "acceptance gate_result is not an all-criteria PASS")
    require(result.get("phase_acceptance") == "READY FOR REVIEW",
            "acceptance gate_result scope is not READY FOR REVIEW")

    artifacts = record.get("artifacts")
    require(isinstance(artifacts, dict), "acceptance artifacts are missing")
    bundle = artifacts.get("gate_bundle")
    require(isinstance(bundle, dict), "acceptance gate bundle is missing")
    require(isinstance(bundle.get("id"), int) and bundle["id"] > 0,
            "acceptance gate artifact id is invalid")
    require(isinstance(bundle.get("sha256"), str)
            and SHA256_RE.fullmatch(bundle["sha256"]) is not None,
            "acceptance gate artifact sha256 is invalid")
    require(bundle.get("expired") is False,
            "acceptance gate artifact is recorded as expired")

    floors = record.get("frozen_suite_floors")
    require(isinstance(floors, dict), "acceptance frozen floors are missing")
    for suite, value in SUITE_FLOORS.items():
        require(floors.get(suite) == value,
                f"acceptance frozen floor for {suite} is not {value}")
    require(floors.get("source_total") == SOURCE_TOTAL,
            f"acceptance frozen source total is not {SOURCE_TOTAL}")
    return record, raw


def check_contract(repo: Path, head: str, publication: str,
                   acceptance: dict) -> tuple[dict, dict]:
    publication_entries = seq.tree_entries(repo, publication)
    head_entries = seq.tree_entries(repo, head)
    key = CONTRACT_PATH.encode("ascii")
    require(publication_entries.get(key) is not None,
            f"{CONTRACT_PATH} is missing at the accepted publication")
    require(head_entries.get(key) == publication_entries[key],
            f"frozen P004 contract {CONTRACT_PATH} differs from the accepted publication")

    raw = blob_at(repo, head, CONTRACT_PATH)
    contract = seq.strict_json(raw)
    minimum = contract.get("minimum_source_suite_counts")
    require(isinstance(minimum, dict), "frozen P004 suite floors are missing")
    for suite, value in SUITE_FLOORS.items():
        require(minimum.get(suite) == value,
                f"frozen P004 floor for {suite} is not {value}")
    require(contract.get("minimum_job_counts", {}).get("source") == SOURCE_TOTAL,
            f"frozen P004 source total is not {SOURCE_TOTAL}")
    require(contract.get("publication_proof_allowlist") == [
        "README.md", "docs/compat/logic-pro/evidence/P004/*.json"],
        "P004 publication allowlist changed")
    return contract, {"path": CONTRACT_PATH, "sha256": sha256(raw)}


def check_evidence(repo: Path, head: str, publication: str) -> dict:
    publication_entries = seq.tree_entries(repo, publication)
    head_entries = seq.tree_entries(repo, head)
    prefix = EVIDENCE_PREFIX.encode("ascii")
    accepted = sorted(path for path in publication_entries if path.startswith(prefix))
    require(len(accepted) >= MIN_EVIDENCE_FILES,
            f"accepted publication exposes only {len(accepted)} P004 evidence files")
    changed = []
    for path in accepted:
        if head_entries.get(path) != publication_entries[path]:
            changed.append(path.decode("utf-8", "backslashreplace"))
    require(not changed,
            "accepted P004 evidence differs at head: " + ", ".join(changed))
    digest = hashlib.sha256()
    for path in accepted:
        mode, kind, oid = publication_entries[path]
        digest.update(path + b"\0" + mode.encode("ascii") + b"\0"
                      + kind.encode("ascii") + b"\0" + oid.encode("ascii") + b"\n")
    return {
        "evidence_prefix": EVIDENCE_PREFIX,
        "evidence_files_checked": len(accepted),
        "evidence_manifest_sha256": digest.hexdigest(),
        "paths": [path.decode("utf-8", "backslashreplace") for path in accepted],
    }


def check(repo: Path, head: str, acceptance_path: str,
          expected_acceptance_sha256: str, expected_source: str,
          expected_publication: str, repository: str) -> dict:
    head = seq.require_commit(repo, head)
    source = seq.require_commit(repo, expected_source)
    publication = seq.require_commit(repo, expected_publication)
    require(source != publication,
            "accepted source and publication must be distinct commits")
    require(SHA256_RE.fullmatch(expected_acceptance_sha256) is not None,
            "expected acceptance SHA-256 is not 64 lowercase hex characters")

    check_ancestor(repo, source, publication, "accepted source -> publication")
    check_ancestor(repo, publication, head, "accepted publication -> validated head")

    acceptance, acceptance_raw = parse_acceptance(
        repo, head, acceptance_path, expected_acceptance_sha256,
        source, publication, repository)
    contract, contract_info = check_contract(repo, head, publication, acceptance)
    evidence = check_evidence(repo, head, publication)

    proof = seq.prove(repo, source, publication)
    require(proof.get("status") == "PASS",
            "accepted source-equivalence proof no longer passes: "
            + "; ".join(proof.get("failures") or []))
    require(proof.get("tested_commit") == source
            and proof.get("publication_commit") == publication,
            "source-equivalence proof is bound to another pair")
    require(proof.get("code_tree_identical") is True,
            "accepted publication no longer has an identical protected source tree")
    require(proof.get("change_count", 0) > 0,
            "accepted publication records no evidence changes")

    report = {
        "schema": SCHEMA,
        "phase": "P004",
        "status": "ACCEPTED_AT_PUBLICATION",
        "scope": ("validates the named accepted publication and its preserved "
                  "evidence at this head; never re-accepts P004 at the head"),
        "head_commit": head,
        "head_advanced": head != publication,
        "accepted_source_commit": source,
        "accepted_publication_commit": publication,
        "acceptance": {
            "path": acceptance_path,
            "sha256": sha256(acceptance_raw),
            "anchored_sha256": expected_acceptance_sha256,
            "status": acceptance.get("status"),
            "gate_run_id": acceptance["gate_run"]["run_id"],
            "gate_job_id": acceptance["gate_run"]["gate_job_id"],
            "gate_artifact_id": acceptance["artifacts"]["gate_bundle"]["id"],
            "gate_status": acceptance["gate_result"]["status"],
            "all_criteria_verdict": acceptance["gate_result"]["all_criteria_verdict"],
            "phase_acceptance": acceptance["gate_result"]["phase_acceptance"],
            "criteria": [
                {"id": name, "verdict": "PASS",
                 "basis": ("original accepted gate artifact "
                           + str(acceptance["artifacts"]["gate_bundle"]["id"])
                           + "; not re-executed at this head")}
                for name in acceptance["gate_result"]["criteria"]
            ],
        },
        "source_equivalence": {
            "status": proof["status"],
            "changed_paths": proof["change_count"],
            "intermediate_commits_verified": proof["intermediate_commits_verified"],
            "code_tree_identical": proof["code_tree_identical"],
            "tested_tree_sha": proof["tested_tree_sha"],
            "publication_tree_sha": proof["publication_tree_sha"],
            "code_tree_manifest_sha256": proof["code_tree_manifest_sha256"],
            "proof_sha256": sha256(json.dumps(proof, indent=2, sort_keys=True).encode()),
        },
        "preserved": {
            "contract": contract_info,
            "suite_floors": dict(SUITE_FLOORS),
            "source_total": SOURCE_TOTAL,
            **evidence,
        },
        "failures": [],
        "limitations": [
            "P004 remains PASSED at its accepted publication; this report is not a "
            "re-acceptance at the validated head.",
            "The accepted publication's original hosted artifacts are not "
            "re-downloaded here; their identities are pinned by the acceptance "
            "record and by P005's p004-preserved criterion.",
            "README.md may change after acceptance under P004's publication "
            "allowlist; evidence bytes and frozen floors may not.",
        ],
    }
    return report


def verify(repo: Path, head: str, acceptance_path: str,
           expected_acceptance_sha256: str, expected_source: str,
           expected_publication: str, repository: str) -> dict:
    try:
        return check(repo, head, acceptance_path, expected_acceptance_sha256,
                     expected_source, expected_publication, repository)
    except (Failure, seq.ProofError, OSError, subprocess.TimeoutExpired,
            UnicodeError, KeyError, TypeError, ValueError) as exc:
        return {
            "schema": SCHEMA,
            "phase": "P004",
            "status": "FAIL",
            "scope": ("validates the named accepted publication; never re-accepts "
                      "P004 at the head"),
            "head_commit": head,
            "head_advanced": None,
            "accepted_source_commit": expected_source,
            "accepted_publication_commit": expected_publication,
            "acceptance": {
                "path": acceptance_path,
                "sha256": None,
                "anchored_sha256": expected_acceptance_sha256,
            },
            "source_equivalence": {"status": "NOT_EVALUATED"},
            "preserved": {},
            "failures": [str(exc)],
            "limitations": [],
        }


def render_markdown(report: dict) -> str:
    lines = [
        "# P004 accepted-publication check",
        "",
        f"- State: **{report['status']}**",
        f"- Validated head: `{report.get('head_commit')}`",
        f"- Accepted source: `{report.get('accepted_source_commit')}`",
        f"- Accepted publication: `{report.get('accepted_publication_commit')}`",
        f"- Head advanced past publication: `{report.get('head_advanced')}`",
    ]
    acceptance = report.get("acceptance") or {}
    if acceptance.get("gate_run_id"):
        lines += [
            f"- Accepted gate run: `{acceptance.get('gate_run_id')}` "
            f"(job `{acceptance.get('gate_job_id')}`, artifact "
            f"`{acceptance.get('gate_artifact_id')}`)",
            f"- Acceptance record: `{acceptance.get('path')}` "
            f"SHA-256 `{acceptance.get('sha256')}`",
        ]
    criteria = acceptance.get("criteria") or []
    if criteria:
        lines += ["", "## Accepted per-criterion verdicts", ""]
        lines += [f"- `{item['id']}`: **{item['verdict']}**" for item in criteria]
        lines += ["", "These verdicts are from the accepted gate artifact, not a "
                  "re-execution at this head."]
    proof = report.get("source_equivalence") or {}
    if proof.get("status") == "PASS":
        lines += [
            "",
            "## Preserved acceptance",
            "",
            f"- A -> B source equivalence: **PASS** "
            f"({proof.get('changed_paths')} documentation-only changes)",
            f"- Protected source tree identical: `{proof.get('code_tree_identical')}`",
            f"- Evidence files byte-identical: "
            f"`{(report.get('preserved') or {}).get('evidence_files_checked')}`",
            f"- Frozen contract: `{(report.get('preserved') or {}).get('contract', {}).get('sha256')}`",
        ]
    if report.get("failures"):
        lines += ["", "## Failures", ""] + [f"- {item}" for item in report["failures"]]
    lines += [
        "",
        "This job does not re-accept P004 at the validated head. It proves the "
        "named accepted publication is intact and still source-equivalent, and "
        "that its evidence and floors were not edited afterwards.",
        "",
    ]
    return "\n".join(lines)


def write_json(path: Path, payload: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n",
                    encoding="utf-8", newline="\n")


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


def _run_git(repo: Path, args: list[str], *, input_data: bytes | None = None,
             extra_env: dict[str, str] | None = None) -> bytes:
    env = {key: value for key, value in os.environ.items()
           if not key.startswith("GIT_")}
    env.update({
        "GIT_CONFIG_NOSYSTEM": "1",
        "GIT_CONFIG_GLOBAL": os.devnull,
        "GIT_NO_REPLACE_OBJECTS": "1",
        "GIT_TERMINAL_PROMPT": "0",
    })
    if extra_env:
        env.update(extra_env)
    command = ["git", "--no-optional-locks", "-c", "core.fsmonitor=false",
               "-c", "core.hooksPath=" + os.devnull, "-c", "core.splitIndex=false",
               "-C", str(repo), *args]
    process = subprocess.run(command, input=input_data, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, check=False, timeout=60,
                             env=env)
    if process.returncode != 0:
        message = process.stderr.decode("utf-8", "replace")[:400]
        raise Failure(f"git {args[0]} exit {process.returncode}: {message}")
    return process.stdout


def mutant_commit(repo: Path, base: str, path: str, mutate) -> str:
    """Build an unreferenced single-file mutant commit without a worktree."""
    entries = seq.tree_entries(repo, base)
    entry = entries.get(path.encode("utf-8"))
    require(entry is not None, f"negative control path {path} is missing at {base}")
    mode, kind, oid = entry
    require(mode == "100644" and kind == "blob",
            f"negative control path {path} is not an ordinary regular file")
    original = seq.git(repo, "cat-file", "blob", oid)[1]
    changed = mutate(original)
    require(changed != original, "negative control mutation changed no bytes")
    blob_oid = _run_git(repo, ["hash-object", "-w", "--no-filters", "--stdin"],
                        input_data=changed).decode("ascii").strip()

    descriptor, index = tempfile.mkstemp(prefix="p004-negative-index-")
    os.close(descriptor)
    os.unlink(index)
    index_env = {"GIT_INDEX_FILE": index}
    identity = {
        "GIT_AUTHOR_NAME": "P004 negative control",
        "GIT_AUTHOR_EMAIL": "p004-negative-control@example.invalid",
        "GIT_COMMITTER_NAME": "P004 negative control",
        "GIT_COMMITTER_EMAIL": "p004-negative-control@example.invalid",
        "GIT_AUTHOR_DATE": "@0 +0000",
        "GIT_COMMITTER_DATE": "@0 +0000",
    }
    try:
        _run_git(repo, ["read-tree", base], extra_env=index_env)
        _run_git(repo, ["update-index", "--add", "--cacheinfo",
                        f"100644,{blob_oid},{path}"], extra_env=index_env)
        tree = _run_git(repo, ["write-tree"], extra_env=index_env).decode("ascii").strip()
        return _run_git(repo, ["commit-tree", tree, "-p", base, "-m",
                               f"P004 negative control: {path}"],
                        extra_env={**index_env, **identity}).decode("ascii").strip()
    finally:
        for candidate in (index, index + ".lock"):
            try:
                os.unlink(candidate)
            except FileNotFoundError:
                pass


def self_test(repo: Path, head: str, acceptance_path: str,
              expected_acceptance_sha256: str, expected_source: str,
              expected_publication: str, repository: str) -> dict:
    baseline = verify(repo, head, acceptance_path, expected_acceptance_sha256,
                      expected_source, expected_publication, repository)
    controls = [
        ("accepted-evidence-byte", EVIDENCE_PREFIX + "predecessors.json",
         "append a byte to an accepted predecessor record"),
        ("acceptance-anchor", acceptance_path,
         "append a byte to the acceptance record"),
        ("frozen-floor-contract", CONTRACT_PATH,
         "append a byte to the frozen P004 contract"),
    ]
    results = []
    baseline_ok = baseline.get("status") == "ACCEPTED_AT_PUBLICATION"
    for control_id, path, description in controls:
        if not baseline_ok:
            results.append({
                "id": control_id, "path": path, "mutation": description,
                "expected": "FAIL", "observed": "NOT_RUN", "rejected": False,
                "failure": "baseline acceptance validation did not pass",
            })
            continue
        try:
            mutant = mutant_commit(repo, seq.require_commit(repo, head), path,
                                   lambda data: data + b"\n")
            observed = verify(repo, mutant, acceptance_path, expected_acceptance_sha256,
                              expected_source, expected_publication, repository)
            rejected = observed.get("status") == "FAIL"
            failure = (observed.get("failures") or ["no failure reported"])[0]
        except (Failure, seq.ProofError, OSError, subprocess.TimeoutExpired) as exc:
            rejected = False
            failure = f"control could not be exercised: {exc}"
        results.append({
            "id": control_id, "path": path, "mutation": description,
            "expected": "FAIL",
            "observed": "FAIL" if rejected else "NOT_REJECTED",
            "rejected": rejected, "failure": failure,
        })
    passed = baseline_ok and all(item["rejected"] for item in results)
    return {
        "schema": CONTROL_SCHEMA,
        "phase": "P004",
        "status": "PASS" if passed else "FAIL",
        "validated_head": head,
        "baseline": {
            "status": baseline.get("status"),
            "failures": baseline.get("failures") or [],
        },
        "controls": results,
        "failures": [] if passed else [
            "accepted-publication baseline did not pass"
            if not baseline_ok else "at least one negative control was not rejected"
        ],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)

    def add_common(sub: argparse.ArgumentParser) -> None:
        sub.add_argument("--repo", type=Path, default=Path("."))
        sub.add_argument("--head", required=True, help="commit to validate; full SHA")
        sub.add_argument("--acceptance", default=ACCEPTANCE_DEFAULT)
        sub.add_argument("--expected-acceptance-sha256", required=True)
        sub.add_argument("--expected-source", required=True)
        sub.add_argument("--expected-publication", required=True)
        sub.add_argument("--repository", default="")
        sub.add_argument("--output", required=True, type=Path)

    verify_parser = subparsers.add_parser("verify")
    add_common(verify_parser)
    verify_parser.add_argument("--output-markdown", type=Path)

    control_parser = subparsers.add_parser("self-test")
    add_common(control_parser)

    args = parser.parse_args(argv)
    repo = args.repo.resolve()
    try:
        if args.command == "verify":
            report = verify(repo, args.head, args.acceptance,
                            args.expected_acceptance_sha256, args.expected_source,
                            args.expected_publication, args.repository)
            write_json(args.output, report)
            if args.output_markdown:
                write_text(args.output_markdown, render_markdown(report))
            print(json.dumps({
                "status": report["status"],
                "head": report.get("head_commit"),
                "publication": report.get("accepted_publication_commit"),
                "head_advanced": report.get("head_advanced"),
                "failures": report.get("failures"),
            }, sort_keys=True))
            return 0 if report["status"] == "ACCEPTED_AT_PUBLICATION" else 1

        report = self_test(repo, args.head, args.acceptance,
                           args.expected_acceptance_sha256, args.expected_source,
                           args.expected_publication, args.repository)
        write_json(args.output, report)
        print(json.dumps({
            "status": report["status"],
            "baseline": report["baseline"]["status"],
            "rejected": [item["id"] for item in report["controls"] if item["rejected"]],
            "failures": report["failures"],
        }, sort_keys=True))
        return 0 if report["status"] == "PASS" else 1
    except (Failure, OSError) as exc:
        print(f"P004 accepted-publication check failed: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
