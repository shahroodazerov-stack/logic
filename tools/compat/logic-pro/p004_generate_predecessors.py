#!/usr/bin/env python3
"""Produce exact-source predecessor review records from real hosted Actions runs.

This is the executable review path, not a hand-authored sign-off. For each
required predecessor phase it discovers a completed ``push`` run on ``main`` at
the supplied commit, requires the contract's exact workflow path and exact job
set, and records the API-observed facts. It never trusts a producer-reported
verdict and never fabricates a run, job or timestamp.

Output (consumed by a separate docs-only publication commit B):
  publication/<phase>-<sha12>-review.json
  predecessors.json
  tested-source.json
  review-manifest.json
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

API = "https://api.github.com"
SHA_RE = re.compile(r"[0-9a-f]{40}\Z")
MAX_PAGES = 10


class ReviewError(RuntimeError):
    """The hosted evidence needed for an honest review is unavailable."""


def api(path: str, token: str | None) -> dict:
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": "darling-p004-predecessor-review",
        "X-GitHub-Api-Version": "2022-11-28",
    }
    if token:
        headers["Authorization"] = "Bearer " + token
    request = urllib.request.Request(API + path, headers=headers)
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            value = json.load(response)
    except urllib.error.HTTPError as exc:
        raise ReviewError(f"GitHub API {path} returned HTTP {exc.code}") from exc
    except (urllib.error.URLError, TimeoutError, ValueError) as exc:
        raise ReviewError(f"GitHub API {path} was unavailable") from exc
    if not isinstance(value, dict):
        raise ReviewError(f"GitHub API {path} did not return an object")
    return value


def scalar(value, label: str, limit: int = 400) -> str:
    if not isinstance(value, str) or not value.strip() or len(value) > limit:
        raise ReviewError(f"{label} is missing or invalid")
    return value


def positive(value, label: str) -> int:
    if type(value) is not int or value <= 0:
        raise ReviewError(f"{label} is not a positive integer")
    return value


def write_json(path: Path, payload) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, sort_keys=True, indent=2) + "\n",
                    encoding="utf-8", newline="\n")


def read_contract(path: Path) -> dict:
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict) or data.get("schema_version") != 1 or data.get("phase") != "P004":
        raise ReviewError("contract is not the P004 gate contract")
    phases = data.get("predecessor_phases")
    if phases != ["P001", "P002", "P003"]:
        raise ReviewError("contract predecessor phase order changed")
    workflows = data.get("predecessor_workflows")
    jobs = data.get("predecessor_jobs")
    for phase in phases:
        scalar(workflows.get(phase) if isinstance(workflows, dict) else None, f"{phase} workflow")
        names = jobs.get(phase) if isinstance(jobs, dict) else None
        if (not isinstance(names, list) or not names
                or any(not isinstance(name, str) or not name for name in names)
                or len(names) != len(set(names))):
            raise ReviewError(f"{phase} job list in the contract is invalid")
    return data


def run_at(repository: str, commit: str, workflow: str, token: str) -> dict | None:
    """Find the one push/main run of this workflow; None while it is pending."""
    query = urllib.parse.urlencode({"head_sha": commit, "event": "push", "per_page": 100})
    seen: list[dict] = []
    for page in range(1, MAX_PAGES + 1):
        payload = api(f"/repos/{repository}/actions/runs?{query}&page={page}", token)
        runs = payload.get("workflow_runs")
        if not isinstance(runs, list):
            raise ReviewError("GitHub Actions run listing is unavailable")
        seen.extend(run for run in runs if isinstance(run, dict))
        if len(runs) < 100:
            break
    matches = [run for run in seen
               if run.get("path") == workflow and run.get("head_sha") == commit]
    if len(matches) != 1:
        raise ReviewError(f"{workflow} at {commit}: expected one push run, found {len(matches)}")
    run = matches[0]
    if run.get("event") != "push" or run.get("head_branch") != "main":
        raise ReviewError(f"{workflow} at {commit}: run is not a main push")
    if run.get("head_sha") != commit:
        raise ReviewError(f"{workflow} at {commit}: run head_sha disagrees")
    # A queued or in-progress predecessor is pending, not a failed review.
    if run.get("status") != "completed":
        return None
    if run.get("conclusion") != "success":
        raise ReviewError(f"{workflow} at {commit}: run did not complete successfully")
    return run


def run_jobs(repository: str, run_id: int, expected: list[str], token: str) -> list[dict]:
    seen: dict[str, list[dict]] = {}
    for page in range(1, MAX_PAGES + 1):
        payload = api(f"/repos/{repository}/actions/runs/{run_id}/jobs?filter=all&per_page=100&page={page}", token)
        jobs = payload.get("jobs")
        if not isinstance(jobs, list):
            raise ReviewError(f"run {run_id}: job listing unavailable")
        for job in jobs:
            if isinstance(job, dict) and job.get("name") in expected:
                seen.setdefault(job["name"], []).append(job)
        if len(jobs) < 100:
            break
    records = []
    for name in expected:
        matching = seen.get(name, [])
        if len(matching) != 1:
            raise ReviewError(f"run {run_id}: job {name!r} appears {len(matching)} times")
        job = matching[0]
        if job.get("status") != "completed" or job.get("conclusion") != "success":
            raise ReviewError(f"run {run_id}: job {name!r} is not successful")
        records.append({
            "name": name,
            "conclusion": "success",
            "status": "completed",
            "job_id": positive(job.get("id"), f"run {run_id} job id"),
            "started_at": scalar(job.get("started_at"), f"run {run_id} job start", 64),
            "completed_at": scalar(job.get("completed_at"), f"run {run_id} job completion", 64),
        })
    return records


def commit_identity(repository: str, commit: str, token: str) -> dict:
    payload = api(f"/repos/{repository}/commits/{commit}", token)
    raw = payload.get("commit")
    git_author = raw.get("author") if isinstance(raw, dict) else None
    if not isinstance(git_author, dict):
        raise ReviewError("commit author metadata is unavailable")
    name = scalar(git_author.get("name"), "commit author name", 80)
    email = scalar(git_author.get("email"), "commit author email", 200)
    login = payload.get("author")
    login = login.get("login") if isinstance(login, dict) else None
    if not isinstance(login, str) or not login.strip():
        login = name
    return {"author": login.strip()[:80], "author_name": name, "author_email": email}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repository", required=True)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--contract", type=Path,
                        default=Path("docs/compat/logic-pro/gates.json"))
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--reviewer", default="github-actions[bot]")
    parser.add_argument("--wait-seconds", type=int, default=3600)
    parser.add_argument("--poll-seconds", type=int, default=60)
    parser.add_argument("--allow-unauthenticated", action="store_true",
                        help="local read-only dry run only; CI requires GITHUB_TOKEN")
    args = parser.parse_args(argv)

    token = os.environ.get("GITHUB_TOKEN")
    if not token and not args.allow_unauthenticated:
        raise ReviewError("GITHUB_TOKEN is required for authenticated Actions reads")
    if SHA_RE.fullmatch(args.commit) is None:
        raise ReviewError("commit must be an exact lowercase 40-hex SHA")
    if not re.fullmatch(r"[A-Za-z0-9_.\[\]-]{1,80}", args.reviewer):
        raise ReviewError("reviewer identity is invalid")
    repository = args.repository
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repository):
        raise ReviewError("repository must be owner/name")
    if args.wait_seconds < 0 or args.poll_seconds < 5:
        raise ReviewError("invalid wait parameters")

    contract = read_contract(args.contract)
    identity = commit_identity(repository, args.commit, token)
    if identity["author"] == args.reviewer:
        raise ReviewError("reviewer must not be the commit author")

    deadline = time.monotonic() + args.wait_seconds
    runs: dict[str, dict] = {}
    while True:
        missing = []
        for phase in contract["predecessor_phases"]:
            if phase in runs:
                continue
            try:
                found = run_at(
                    repository, args.commit,
                    contract["predecessor_workflows"][phase], token)
            except ReviewError as exc:
                if "expected one push run, found 0" in str(exc):
                    missing.append(phase)
                    continue
                raise
            if found is None:
                missing.append(phase)
            else:
                runs[phase] = found
        if not missing:
            break
        if time.monotonic() >= deadline:
            raise ReviewError("timed out waiting for main push runs: " + ", ".join(missing))
        print(f"Waiting for {', '.join(missing)} at {args.commit}...", flush=True)
        time.sleep(args.poll_seconds)

    generated_at = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    output = args.output
    phases = []
    manifest_reviews = []
    for phase in contract["predecessor_phases"]:
        run = runs[phase]
        run_id = positive(run.get("id"), f"{phase} run id")
        jobs = run_jobs(repository, run_id, contract["predecessor_jobs"][phase], token)
        filename = f"{phase.lower()}-{args.commit[:12]}-review.json"
        review = {
            "schema_version": 1,
            "phase": phase,
            "source_commit": args.commit,
            "verdict": "PASS",
            "conclusion": "success",
            "event": "push",
            "head_branch": "main",
            "run_id": run_id,
            "run_attempt": positive(run.get("run_attempt"), f"{phase} run attempt"),
            "run_url": scalar(run.get("html_url"), f"{phase} run URL", 300),
            "workflow_path": contract["predecessor_workflows"][phase],
            "workflow_id": positive(run.get("workflow_id"), f"{phase} workflow id"),
            "repository": repository,
            "reviewer": args.reviewer,
            "reviewer_identity": {
                "kind": "automated-ci-review",
                "login": args.reviewer,
                "method": "GitHub Actions API read of the exact completed run and jobs",
                "limitation": "CI automation, not an independent human sign-off",
            },
            "author": identity["author"],
            "author_name": identity["author_name"],
            "author_email": identity["author_email"],
            "reviewed_at": generated_at,
            "jobs": jobs,
            "scope": "exact-source predecessor acceptance for P004; not a Logic Pro or P004 pass",
        }
        path = output / "publication" / filename
        write_json(path, review)
        data = path.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        manifest_reviews.append({
            "phase": phase,
            "path": f"publication/{filename}",
            "sha256": digest,
            "size_bytes": len(data),
        })
        phases.append({
            "author": identity["author"],
            "author_email": identity["author_email"],
            "author_name": identity["author_name"],
            "conclusion": "success",
            "event": "push",
            "head_branch": "main",
            "phase": phase,
            "reviewed_at": generated_at,
            "reviewer": args.reviewer,
            "run_attempt": review["run_attempt"],
            "run_id": run_id,
            "run_url": review["run_url"],
            "source_commit": args.commit,
            "status": "PASS",
            "verdict": "PASS",
            "workflow_path": review["workflow_path"],
            "evidence": {
                "path": f"publication/{filename}",
                "sha256": digest,
                "size_bytes": len(data),
            },
        })

    write_json(output / "predecessors.json", {
        "schema_version": 1,
        "phase": "P004",
        "tested_source_commit": args.commit,
        "repository": repository,
        "reviewer": args.reviewer,
        "generated_at": generated_at,
        "phases": phases,
    })
    write_json(output / "tested-source.json", {
        "schema_version": 1,
        "phase": "P004",
        "tested_sha": args.commit,
    })
    write_json(output / "review-manifest.json", {
        "schema_version": 1,
        "phase": "P004",
        "tested_source_commit": args.commit,
        "repository": repository,
        "reviewer": args.reviewer,
        "generated_at": generated_at,
        "reviews": manifest_reviews,
    })
    print(f"Generated {len(phases)} exact-source reviews for {args.commit} under {output}")
    for phase in phases:
        print(f"  {phase['phase']}: run {phase['run_id']} {phase['workflow_path']}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except ReviewError as exc:
        print(f"P004 predecessor review generation failed: {exc}", file=sys.stderr)
        sys.exit(2)
