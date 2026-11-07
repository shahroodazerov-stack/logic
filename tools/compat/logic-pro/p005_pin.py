#!/usr/bin/env python3
"""Pin and verify P005 hashes from committed bytes, never a working tree.

The P005 contract binds evidence files by SHA-256. On Windows, core.autocrlf
checks those files out with CRLF while git stores LF, so hashing the working
file produced a contract that the Linux gate could never satisfy. This tool
always reads the blob from git (`HEAD:path` or the index), so the digest is the
one CI will compute, and `--check` also proves each bound path is declared
`eol=lf` in .gitattributes.

Usage:
  python3 -B tools/compat/logic-pro/p005_pin.py --pin   --source index
  python3 -B tools/compat/logic-pro/p005_pin.py --check --source head
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

CONTRACT = "docs/compat/logic-pro/gates-p005.json"
WORKFLOW = ".github/workflows/p005-targets.yml"
TOOL = "tools/compat/logic-pro/inspect_logic_bundle.py"
PIN_RE = re.compile(rb"P005_CONTRACT_SHA256: ([0-9a-f]{64})")


class Failure(ValueError):
    pass


def git(repo: Path, *args: str) -> bytes:
    process = subprocess.run(
        ["git", "-C", str(repo), *args],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False,
        env={k: v for k, v in __import__("os").environ.items()
             if not k.startswith("GIT_")},
    )
    if process.returncode != 0:
        raise Failure(f"git {' '.join(args)}: "
                      f"{process.stderr.decode('utf-8', 'replace')[:300]}")
    return process.stdout


def blob(repo: Path, source: str, path: str) -> bytes:
    ref = "HEAD" if source == "head" else ""
    return git(repo, "cat-file", "blob", f"{ref}:{path}")


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def bindings(contract: dict) -> dict[str, str]:
    """expected-hash key -> repository path, for present files only."""
    pairs: dict[str, str] = {}
    for key, path in (contract.get("required_files") or {}).items():
        expected = contract.get("expected") or {}
        if isinstance(path, str) and f"{key}_sha256" in expected:
            pairs[f"{key}_sha256"] = path
    if "tool_sha256" in (contract.get("expected") or {}):
        pairs["tool_sha256"] = TOOL
    return pairs


def attr_is_lf(repo: Path, path: str) -> bool:
    out = git(repo, "check-attr", "eol", "--", path).decode("utf-8", "replace")
    return out.strip().endswith(": lf")


def check(repo: Path, source: str) -> int:
    contract_bytes = blob(repo, source, CONTRACT)
    contract = json.loads(contract_bytes)
    workflow = blob(repo, source, WORKFLOW)
    problems: list[str] = []

    declared = PIN_RE.search(workflow)
    if declared is None:
        problems.append(f"{WORKFLOW}: no P005_CONTRACT_SHA256 pin")
    elif declared.group(1).decode() != sha256(contract_bytes):
        problems.append(
            f"contract pin {declared.group(1).decode()} != committed contract "
            f"sha256 {sha256(contract_bytes)}")

    for key, path in bindings(contract).items():
        expected = contract["expected"][key]
        try:
            data = blob(repo, source, path)
        except Failure as exc:
            problems.append(f"{path}: cannot read committed blob: {exc}")
            continue
        actual = sha256(data)
        if actual != expected:
            problems.append(f"{key}: pinned {expected} != committed {actual} ({path})")
        if b"\r" in data:
            problems.append(f"{path}: committed blob contains CR (must be LF)")
        if not attr_is_lf(repo, path):
            problems.append(f"{path}: .gitattributes does not force eol=lf")
    if not attr_is_lf(repo, CONTRACT):
        problems.append(f"{CONTRACT}: .gitattributes does not force eol=lf")
    if not attr_is_lf(repo, WORKFLOW):
        problems.append(f"{WORKFLOW}: .gitattributes does not force eol=lf")

    if problems:
        for problem in problems:
            print(f"FAIL {problem}", file=sys.stderr)
        return 1
    print(f"OK {source}: {len(bindings(contract))} bound files hash to committed "
          f"LF bytes; contract pin {sha256(contract_bytes)}")
    return 0


def pin(repo: Path) -> int:
    contract_path = repo / CONTRACT
    contract = json.loads(contract_path.read_text(encoding="utf-8"))
    rows: list[tuple[str, str, str]] = []
    for key, path in bindings(contract).items():
        try:
            data = blob(repo, "index", path)
        except Failure as exc:
            raise Failure(f"{path} is not staged: {exc}") from exc
        digest = sha256(data)
        contract["expected"][key] = digest
        rows.append((key, path, digest))
    contract_path.write_text(
        json.dumps(contract, indent=2, sort_keys=True) + "\n",
        encoding="utf-8", newline="\n")
    contract_digest = sha256(contract_path.read_bytes())
    workflow_path = repo / WORKFLOW
    workflow = workflow_path.read_text(encoding="utf-8")
    workflow, count = re.subn(r"P005_CONTRACT_SHA256: [0-9a-f]{64}",
                              f"P005_CONTRACT_SHA256: {contract_digest}", workflow)
    if count != 1:
        raise Failure(f"{WORKFLOW}: expected exactly one contract pin, found {count}")
    workflow_path.write_text(workflow, encoding="utf-8", newline="\n")
    for key, path, digest in rows:
        print(f"PIN {key} {digest} {path}")
    print(f"PIN contract {contract_digest} {CONTRACT}")
    print("Stage the contract and workflow, then run --check --source index.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo", type=Path, default=Path("."))
    parser.add_argument("--source", choices=("head", "index"))
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--check", action="store_true")
    group.add_argument("--pin", action="store_true")
    args = parser.parse_args(argv)
    repo = args.repo.resolve()
    try:
        if args.pin:
            return pin(repo)
        return check(repo, args.source or "head")
    except Failure as exc:
        print(f"FAIL {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
