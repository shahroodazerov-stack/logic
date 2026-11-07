#!/usr/bin/env python3
"""Fail-closed P006 gate: freeze canonical workloads, never invent a reference Mac.

Exit codes: 0 PASS, 1 FAIL, 3 BLOCKED.

The static criteria (workload completeness and mandatory feature coverage) are
evaluated from committed bytes. The reference criteria require an actual Intel
Mac baseline and an independent reproduction; when those records are absent the
criteria are BLOCKED, never PASS. A present but malformed or contradictory
record FAILS. The gate recomputes hashes, ranges, Intel eligibility and operator
separation instead of trusting any status written by the collector.
"""
from __future__ import annotations

import argparse
import copy
import hashlib
import json
import math
import re
import shutil
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

SCHEMA = "darling.p006.gate-report.v1"
CONTRACT_SCHEMA = "darling.p006.contract.v1"
SELF_TEST_SCHEMA = "darling.p006.self-test.v1"
HEX64 = re.compile(r"[0-9a-f]{64}\Z")
HEX40 = re.compile(r"[0-9a-f]{40}\Z")
TIMESTAMP = re.compile(r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d+)?Z\Z")
PLACEHOLDER = re.compile(
    r"^(?:tbd|todo|n/a|na|none|null|nil|unknown|placeholder|changeme|fixme|xxx|"
    r"<[^>]*>|\.\.\.|-{1,}|_{1,})\Z",
    re.IGNORECASE,
)
COMPARATORS = {"equals", "numeric_within", "parse_shape", "file_exists"}
DETERMINISM = {"deterministic", "structural", "measured"}

MANDATORY_CATEGORIES = (
    "project-creation-exchange",
    "track-channel-strip-types",
    "recording",
    "playback",
    "editing",
    "midi",
    "stock-instruments-effects",
    "automation",
    "routing",
    "tempo",
    "sound-library",
    "plugin-hosting",
    "save-recovery",
    "export",
    "video-scoring",
    "surround-spatial",
    "version-specific",
    "project-integrity",
    "realtime-operation",
)
EXPECTED_WORKLOADS = tuple(f"W{i:02d}" for i in range(1, 20))
CRITERIA = (
    ("workload-completeness", "Every workload has fixed inputs, exact steps, expected outputs, feature applicability and reset instructions"),
    ("intel-baseline-three-repeats", "The Intel baseline completes three repeat runs with matching semantic results and measured metric ranges"),
    ("mandatory-feature-coverage", "Every mandatory Intel feature category maps to at least one workload"),
    ("independent-reproduction", "A second operator or clean lab session reproduces the baseline"),
)


class E(ValueError):
    pass


def req(condition, message):
    if not condition:
        raise E(message)


def s(value, where, minimum=1):
    req(isinstance(value, str) and value.strip(), f"{where}: non-empty string required")
    text = value.strip()
    req(PLACEHOLDER.fullmatch(text) is None, f"{where}: placeholder value {text!r}")
    req(re.search(r"[A-Za-z0-9]", text) is not None, f"{where}: value has no substantive characters")
    req(len(text) >= minimum, f"{where}: at least {minimum} characters required")
    return text


def integer(value, where, minimum=0):
    req(type(value) is int and value >= minimum, f"{where}: integer >= {minimum} required")
    return value


def digest(value, where):
    req(isinstance(value, str) and HEX64.fullmatch(value) is not None, f"{where}: lowercase SHA-256 required")
    return value


def commit(value, where):
    req(isinstance(value, str) and HEX40.fullmatch(value) is not None, f"{where}: lowercase 40-hex commit required")
    return value


def safe_relative(value, where):
    text = s(value, where)
    req("\\" not in text and "\x00" not in text, f"{where}: unsafe path")
    req(not text.startswith("/") and re.match(r"^[A-Za-z]:", text) is None, f"{where}: absolute path")
    req(all(part not in ("", ".", "..") for part in text.split("/")), f"{where}: unsafe path segment")
    return text


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    hasher = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            hasher.update(chunk)
    return hasher.hexdigest()


def strict_json(path: Path, where: str):
    req(path.is_file() and not path.is_symlink(), f"{where}: missing regular file {path}")
    data = path.read_bytes()
    req(data, f"{where}: empty file")
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise E(f"{where}: invalid UTF-8: {exc}") from exc
    req("\x00" not in text, f"{where}: NUL byte")

    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise E(f"{where}: duplicate JSON key {key!r}")
            result[key] = value
        return result

    def constants(value):
        raise E(f"{where}: non-finite JSON number {value!r}")

    try:
        obj = json.loads(text, object_pairs_hook=pairs, parse_constant=constants)
    except E:
        raise
    except ValueError as exc:
        raise E(f"{where}: invalid JSON: {exc}") from exc
    req(isinstance(obj, (dict, list)), f"{where}: JSON object or array required")
    return obj


def parse_time(value, where):
    text = s(value, where)
    req(TIMESTAMP.fullmatch(text) is not None, f"{where}: UTC timestamp required")
    try:
        parsed = datetime.fromisoformat(text.replace("Z", "+00:00"))
    except ValueError as exc:
        raise E(f"{where}: invalid timestamp: {exc}") from exc
    req(parsed.tzinfo is not None, f"{where}: timezone required")
    return parsed


def version_tuple(value, where):
    text = s(value, where)
    parts = text.split(".")
    req(all(part.isdigit() for part in parts), f"{where}: dotted numeric version required")
    return tuple(int(part) for part in parts)


def reject_unknown(mapping, allowed, where):
    req(isinstance(mapping, dict), f"{where}: object required")
    unknown = sorted(set(mapping) - set(allowed))
    req(not unknown, f"{where}: unknown fields {unknown}")


def scan_placeholders(value, where="value"):
    if isinstance(value, dict):
        for key, item in value.items():
            scan_placeholders(item, f"{where}.{key}")
    elif isinstance(value, list):
        for index, item in enumerate(value):
            scan_placeholders(item, f"{where}[{index}]")
    elif isinstance(value, str):
        if not value.strip() or PLACEHOLDER.fullmatch(value.strip()):
            raise E(f"{where}: placeholder or empty string {value!r}")


def load_contract(path: Path):
    contract = strict_json(path, "contract")
    reject_unknown(
        contract,
        {"schema_version", "phase", "title", "frozen_at", "target", "fixtures", "spec_files",
         "feature_categories", "baseline_policy", "reproduction_policy", "lab_requirements"},
        "contract",
    )
    req(contract.get("schema_version") == CONTRACT_SCHEMA, "contract.schema_version")
    req(contract.get("phase") == "P006", "contract.phase")
    s(contract.get("title"), "contract.title", 10)
    s(contract.get("frozen_at"), "contract.frozen_at", 10)

    target = contract.get("target")
    reject_unknown(target, {"logic_version", "logic_build", "architecture", "minimum_macos",
                            "distribution", "arm_execution_claimed"}, "contract.target")
    req(target.get("architecture") == "x86_64", "contract.target.architecture")
    req(target.get("minimum_macos") == "14.4", "contract.target.minimum_macos")
    req(target.get("logic_version") == "11.2.2", "contract.target.logic_version")
    req(target.get("logic_build") == "6387", "contract.target.logic_build")
    req(target.get("arm_execution_claimed") is False, "contract.target.arm_execution_claimed")
    s(target.get("distribution"), "contract.target.distribution", 10)

    fixtures = contract.get("fixtures")
    req(isinstance(fixtures, list) and len(fixtures) >= 4, "contract.fixtures")
    fixture_ids = set()
    for index, fixture in enumerate(fixtures):
        where = f"contract.fixtures[{index}]"
        reject_unknown(fixture, {"id", "path", "sha256", "bytes", "media_type",
                                 "description", "provenance", "license"}, where)
        fid = s(fixture.get("id"), f"{where}.id")
        req(fid not in fixture_ids, f"{where}: duplicate fixture id {fid}")
        fixture_ids.add(fid)
        rel = safe_relative(fixture.get("path"), f"{where}.path")
        digest(fixture.get("sha256"), f"{where}.sha256")
        integer(fixture.get("bytes"), f"{where}.bytes", 1)
        s(fixture.get("media_type"), f"{where}.media_type")
        s(fixture.get("description"), f"{where}.description", 20)
        s(fixture.get("provenance"), f"{where}.provenance", 20)
        req("CC0" in s(fixture.get("license"), f"{where}.license", 5), f"{where}.license: CC0 required")
        source = path.parent / rel
        req(source.is_file() and not source.is_symlink(), f"{where}: fixture file missing: {rel}")
        actual = sha256_file(source)
        req(actual == fixture["sha256"], f"{where}: fixture hash differs: {actual}")
        req(source.stat().st_size == fixture["bytes"], f"{where}: fixture size differs")

    spec_files = contract.get("spec_files")
    req(isinstance(spec_files, list) and len(spec_files) >= 3, "contract.spec_files")
    pinned_specs = set()
    for index, item in enumerate(spec_files):
        where = f"contract.spec_files[{index}]"
        reject_unknown(item, {"path", "sha256"}, where)
        rel = safe_relative(item.get("path"), f"{where}.path")
        req(rel not in pinned_specs, f"{where}: duplicate spec path")
        pinned_specs.add(rel)
        digest(item.get("sha256"), f"{where}.sha256")
        target = path.parent / rel
        req(target.is_file() and not target.is_symlink(), f"{where}: spec missing: {rel}")
        actual = sha256_file(target)
        req(actual == item["sha256"], f"{where}: spec hash differs: {actual}")

    categories = contract.get("feature_categories")
    req(isinstance(categories, list), "contract.feature_categories")
    category_by_id = {}
    for index, category in enumerate(categories):
        where = f"contract.feature_categories[{index}]"
        reject_unknown(category, {"id", "title", "mandatory", "applies_to", "obligation"}, where)
        cid = s(category.get("id"), f"{where}.id")
        req(cid not in category_by_id, f"{where}: duplicate category {cid}")
        s(category.get("title"), f"{where}.title", 4)
        req(type(category.get("mandatory")) is bool, f"{where}.mandatory: boolean required")
        req(category.get("applies_to") in {"intel", "p069"}, f"{where}.applies_to")
        if category["applies_to"] == "p069":
            req(category["mandatory"] is False, f"{where}: P069 obligation cannot be mandatory for Intel")
            s(category.get("obligation"), f"{where}.obligation", 30)
        else:
            req("obligation" not in category, f"{where}: Intel category cannot carry a P069 obligation")
        category_by_id[cid] = category
    missing_categories = sorted(set(MANDATORY_CATEGORIES) - set(category_by_id))
    req(not missing_categories, f"contract.feature_categories: missing {missing_categories}")
    for cid in MANDATORY_CATEGORIES:
        req(category_by_id[cid]["mandatory"] is True and category_by_id[cid]["applies_to"] == "intel",
            f"contract.feature_categories.{cid}: mandatory Intel category required")
    req("apple-silicon-features" in category_by_id, "contract.feature_categories: P069 obligation missing")
    req(category_by_id["apple-silicon-features"]["applies_to"] == "p069",
        "contract.feature_categories.apple-silicon-features")

    policy = contract.get("baseline_policy")
    reject_unknown(policy, {"required_repeats", "required_architecture", "required_minimum_macos",
                            "metrics", "audio_tolerances", "sample_size_rationale"},
                   "contract.baseline_policy")
    req(policy.get("required_repeats") == 3, "contract.baseline_policy.required_repeats")
    req(policy.get("required_architecture") == "x86_64", "contract.baseline_policy.required_architecture")
    req(policy.get("required_minimum_macos") == "14.4", "contract.baseline_policy.required_minimum_macos")
    s(policy.get("sample_size_rationale"), "contract.baseline_policy.sample_size_rationale", 40)
    metrics = policy.get("metrics")
    req(isinstance(metrics, list) and len(metrics) == 5, "contract.baseline_policy.metrics")
    metric_ids = set()
    for index, metric in enumerate(metrics):
        where = f"contract.baseline_policy.metrics[{index}]"
        reject_unknown(metric, {"id", "unit", "max_relative_spread"}, where)
        mid = s(metric.get("id"), f"{where}.id")
        req(mid not in metric_ids, f"{where}: duplicate metric")
        metric_ids.add(mid)
        s(metric.get("unit"), f"{where}.unit")
        spread = metric.get("max_relative_spread")
        req(type(spread) in (int, float) and 0 < spread <= 1, f"{where}.max_relative_spread")
    tolerated = policy.get("audio_tolerances")
    reject_unknown(tolerated, {"gain_db", "frequency_hz", "null_residual_dbfs_max", "duration_seconds"},
                   "contract.baseline_policy.audio_tolerances")
    for key in ("gain_db", "frequency_hz", "duration_seconds"):
        req(type(tolerated.get(key)) in (int, float) and tolerated[key] > 0,
            f"contract.baseline_policy.audio_tolerances.{key}")
    req(tolerated.get("null_residual_dbfs_max") <= -60,
        "contract.baseline_policy.audio_tolerances.null_residual_dbfs_max")

    reproduction = contract.get("reproduction_policy")
    reject_unknown(reproduction, {"accepted_kinds", "requires_same_inputs",
                                  "requires_matching_semantic_digest", "metric_tolerance"},
                   "contract.reproduction_policy")
    req(reproduction.get("accepted_kinds") == ["second_operator", "clean_lab_session"],
        "contract.reproduction_policy.accepted_kinds")
    req(reproduction.get("requires_same_inputs") is True, "contract.reproduction_policy.requires_same_inputs")
    req(reproduction.get("requires_matching_semantic_digest") is True,
        "contract.reproduction_policy.requires_matching_semantic_digest")
    s(reproduction.get("metric_tolerance"), "contract.reproduction_policy.metric_tolerance", 10)
    req(isinstance(contract.get("lab_requirements"), dict) and len(contract["lab_requirements"]) >= 6,
        "contract.lab_requirements")
    return contract


def load_specs(directory: Path, contract):
    files = sorted(directory.glob("*.json"))
    req(files, f"specs: no JSON files under {directory}")
    pinned = {item["path"] for item in contract["spec_files"]}
    found = {f"specs/{path.name}" for path in files}
    req(found == pinned, f"specs: files differ from the contract pins: {sorted(found ^ pinned)}")
    workloads = []
    for path in files:
        payload = strict_json(path, f"specs/{path.name}")
        req(isinstance(payload, list), f"specs/{path.name}: top-level array required")
        workloads.extend(payload)
    req(len(workloads) == 19, f"specs: expected 19 workloads, found {len(workloads)}")
    fixture_ids = {item["id"] for item in contract["fixtures"]}
    category_ids = {item["id"] for item in contract["feature_categories"]}
    intel_categories = {item["id"] for item in contract["feature_categories"]
                        if item["applies_to"] == "intel"}
    seen = set()
    for index, workload in enumerate(workloads):
        where = f"workloads[{index}]"
        reject_unknown(workload, {"id", "title", "feature_categories", "fixtures", "preconditions",
                                  "steps", "expected_outputs", "reset", "determinism"}, where)
        wid = s(workload.get("id"), f"{where}.id")
        req(wid not in seen, f"{where}: duplicate workload id {wid}")
        seen.add(wid)
        req(re.fullmatch(r"W\d{2}-[a-z0-9-]+", wid) is not None, f"{where}.id: Wnn-slug required")
        s(workload.get("title"), f"{where}.title", 10)
        s(workload.get("preconditions"), f"{where}.preconditions", 30)
        req(workload.get("determinism") in DETERMINISM, f"{where}.determinism")

        categories = workload.get("feature_categories")
        req(isinstance(categories, list) and categories, f"{where}.feature_categories")
        req(len(categories) == len(set(categories)), f"{where}.feature_categories: duplicates")
        for category in categories:
            req(s(category, f"{where}.feature_categories") in category_ids,
                f"{where}.feature_categories: unknown category {category!r}")
            req(category in intel_categories, f"{where}: P069-only category cannot be an Intel workload")

        fixture_refs = workload.get("fixtures")
        req(isinstance(fixture_refs, list), f"{where}.fixtures")
        req(len(fixture_refs) == len(set(fixture_refs)), f"{where}.fixtures: duplicates")
        for fixture in fixture_refs:
            req(s(fixture, f"{where}.fixtures") in fixture_ids,
                f"{where}.fixtures: unknown fixture {fixture!r}")

        steps = workload.get("steps")
        req(isinstance(steps, list) and len(steps) >= 6, f"{where}.steps: at least six exact steps required")
        req(len(steps) == len(set(steps)), f"{where}.steps: duplicate step text")
        for step_index, step in enumerate(steps):
            s(step, f"{where}.steps[{step_index}]", 12)

        outputs = workload.get("expected_outputs")
        req(isinstance(outputs, list) and len(outputs) >= 4, f"{where}.expected_outputs: at least four required")
        names = set()
        for output_index, output in enumerate(outputs):
            out_where = f"{where}.expected_outputs[{output_index}]"
            reject_unknown(output, {"name", "comparator", "expected", "tolerance"}, out_where)
            name = s(output.get("name"), f"{out_where}.name")
            req(name not in names, f"{out_where}: duplicate output name")
            names.add(name)
            comparator = output.get("comparator")
            req(comparator in COMPARATORS, f"{out_where}.comparator")
            req("expected" in output, f"{out_where}.expected: missing")
            expected = output["expected"]
            if comparator == "numeric_within":
                req(type(expected) in (int, float) and math.isfinite(expected), f"{out_where}.expected: finite number required")
                req(type(output.get("tolerance")) in (int, float) and output["tolerance"] >= 0,
                    f"{out_where}.tolerance: non-negative number required")
            else:
                req("tolerance" not in output, f"{out_where}.tolerance: only numeric_within carries a tolerance")
                if comparator in {"parse_shape", "file_exists"}:
                    s(expected, f"{out_where}.expected", 10)
                else:
                    req(isinstance(expected, (str, int, float, bool, list, dict)), f"{out_where}.expected")

        reset = workload.get("reset")
        reject_unknown(reset, {"instructions", "verification"}, f"{where}.reset")
        s(reset.get("instructions"), f"{where}.reset.instructions", 30)
        s(reset.get("verification"), f"{where}.reset.verification", 30)
        scan_placeholders(workload, where)

    expected_ids = set(EXPECTED_WORKLOADS)
    actual_prefixes = {wid[:3] for wid in seen}
    req(actual_prefixes == expected_ids, f"specs: workload ids must be W01-W19, found {sorted(actual_prefixes)}")
    return workloads


def coverage(contract, workloads):
    mapped = {category: [] for category in MANDATORY_CATEGORIES}
    for workload in workloads:
        for category in workload["feature_categories"]:
            mapped.setdefault(category, []).append(workload["id"])
    missing = sorted(category for category in MANDATORY_CATEGORIES if not mapped.get(category))
    return mapped, missing


def make_metric(metric_id, samples, unit):
    values = [float(value) for value in samples]
    ordered = sorted(values)
    median = ordered[len(ordered) // 2]
    return {
        "id": metric_id,
        "unit": unit,
        "samples": values,
        "min": min(values),
        "max": max(values),
        "median": median,
        "relative_spread": (max(values) - min(values)) / median if median else float("inf"),
    }


def validate_metric_set(metrics, policy, where):
    req(isinstance(metrics, list), f"{where}: array required")
    expected = {item["id"]: item for item in policy["metrics"]}
    found = {}
    for index, metric in enumerate(metrics):
        item_where = f"{where}[{index}]"
        reject_unknown(metric, {"id", "unit", "samples", "min", "max", "median", "relative_spread"}, item_where)
        mid = s(metric.get("id"), f"{item_where}.id")
        req(mid not in found, f"{item_where}: duplicate metric")
        found[mid] = metric
        samples = metric.get("samples")
        req(isinstance(samples, list) and len(samples) == 3, f"{item_where}.samples: three samples required")
        req(all(type(value) in (int, float) and math.isfinite(value) and value > 0 for value in samples),
            f"{item_where}.samples: positive finite numbers required")
        expected_metric = expected.get(mid)
        req(expected_metric is not None, f"{item_where}: undeclared metric")
        req(metric.get("unit") == expected_metric["unit"], f"{item_where}.unit")
        recomputed = make_metric(mid, samples, expected_metric["unit"])
        for field in ("min", "max", "median", "relative_spread"):
            req(type(metric.get(field)) in (int, float), f"{item_where}.{field}: number required")
            req(abs(float(metric[field]) - recomputed[field]) <= 1e-9,
                f"{item_where}.{field}: differs from the recomputed {recomputed[field]!r}")
        limit = expected_metric["max_relative_spread"]
        req(recomputed["relative_spread"] <= limit + 1e-12,
            f"{item_where}: relative spread {recomputed['relative_spread']:.6f} exceeds {limit}")
    req(set(found) == set(expected), f"{where}: metric set differs from the frozen contract")
    return found


def artifact_ok(evidence_dir: Path, artifact, where):
    reject_unknown(artifact, {"path", "sha256"}, where)
    rel = safe_relative(artifact.get("path"), f"{where}.path")
    digest(artifact.get("sha256"), f"{where}.sha256")
    target = (evidence_dir / rel).resolve()
    root = evidence_dir.resolve()
    req(target.is_relative_to(root), f"{where}.path: escapes the evidence directory")
    req(target.is_file() and not target.is_symlink(), f"{where}: artifact missing: {rel}")
    req(sha256_file(target) == artifact["sha256"], f"{where}: artifact hash differs")


def validate_baseline(report, evidence_dir, contract, contract_hash):
    reject_unknown(report, {"schema_version", "phase", "contract_sha256", "lab", "baseline"}, "reference-report")
    req(report.get("schema_version") == "darling.p006.reference-report.v1", "reference-report.schema_version")
    req(report.get("phase") == "P006", "reference-report.phase")
    req(report.get("contract_sha256") == contract_hash, "reference-report.contract_sha256")
    lab = report.get("lab")
    reject_unknown(lab, {"hardware", "os", "application", "binding", "operator", "session_id"}, "reference-report.lab")
    hardware = lab.get("hardware")
    reject_unknown(hardware, {"arch", "cpu_brand", "rosetta_translated", "arm64_capable"}, "reference-report.lab.hardware")
    req(hardware.get("arch") == "x86_64", "reference-report.lab.hardware.arch")
    req("Intel" in s(hardware.get("cpu_brand"), "reference-report.lab.hardware.cpu_brand"),
        "reference-report.lab.hardware.cpu_brand")
    req(hardware.get("rosetta_translated") is False, "reference-report.lab.hardware.rosetta_translated")
    req(hardware.get("arm64_capable") is False, "reference-report.lab.hardware.arm64_capable")
    os_info = lab.get("os")
    reject_unknown(os_info, {"version", "build"}, "reference-report.lab.os")
    req(version_tuple(os_info.get("version"), "reference-report.lab.os.version") >= (14, 4),
        "reference-report.lab.os.version: below the macOS 14.4 floor")
    s(os_info.get("build"), "reference-report.lab.os.build", 4)
    application = lab.get("application")
    reject_unknown(application, {"version", "build"}, "reference-report.lab.application")
    req(application.get("version") == contract["target"]["logic_version"], "reference-report.lab.application.version")
    req(application.get("build") == contract["target"]["logic_build"], "reference-report.lab.application.build")
    binding = lab.get("binding")
    reject_unknown(binding, {"commit", "run_id"}, "reference-report.lab.binding")
    commit(binding.get("commit"), "reference-report.lab.binding.commit")
    req(isinstance(binding.get("run_id"), str) and binding["run_id"].isdigit(), "reference-report.lab.binding.run_id")
    s(lab.get("operator"), "reference-report.lab.operator")
    s(lab.get("session_id"), "reference-report.lab.session_id")

    baseline = report.get("baseline")
    reject_unknown(baseline, {"started_at", "finished_at", "semantic_digest", "runs", "metrics"}, "reference-report.baseline")
    started = parse_time(baseline.get("started_at"), "reference-report.baseline.started_at")
    finished = parse_time(baseline.get("finished_at"), "reference-report.baseline.finished_at")
    req(started < finished, "reference-report.baseline: start must precede finish")
    digest(baseline.get("semantic_digest"), "reference-report.baseline.semantic_digest")
    runs = baseline.get("runs")
    req(isinstance(runs, list) and len(runs) == 3, "reference-report.baseline.runs: exactly three required")
    req([run.get("index") for run in runs] == [1, 2, 3], "reference-report.baseline.runs: indexes 1,2,3 required")
    run_ids = set()
    transcript_hashes = set()
    digests = set()
    previous_finish = None
    for index, run in enumerate(runs):
        where = f"reference-report.baseline.runs[{index}]"
        reject_unknown(run, {"index", "id", "started_at", "finished_at", "semantic_digest", "transcript"}, where)
        run_id = s(run.get("id"), f"{where}.id")
        req(run_id not in run_ids, f"{where}: run id reused")
        run_ids.add(run_id)
        run_start = parse_time(run.get("started_at"), f"{where}.started_at")
        run_finish = parse_time(run.get("finished_at"), f"{where}.finished_at")
        req(run_start < run_finish, f"{where}: start must precede finish")
        req(run_start >= started and run_finish <= finished, f"{where}: run escapes the baseline interval")
        if previous_finish is not None:
            req(run_start >= previous_finish, f"{where}: runs overlap")
        previous_finish = run_finish
        run_digest = digest(run.get("semantic_digest"), f"{where}.semantic_digest")
        digests.add(run_digest)
        transcript = run.get("transcript")
        artifact_ok(evidence_dir, transcript, f"{where}.transcript")
        req(transcript["sha256"] not in transcript_hashes, f"{where}: transcript copies another run")
        transcript_hashes.add(transcript["sha256"])
    req(len(digests) == 1, "reference-report.baseline.runs: semantic results differ")
    req(runs[0]["semantic_digest"] == baseline["semantic_digest"],
        "reference-report.baseline: summary digest differs from the runs")
    validate_metric_set(baseline.get("metrics"), contract["baseline_policy"], "reference-report.baseline.metrics")
    return {
        "operator": lab["operator"],
        "session_id": lab["session_id"],
        "semantic_digest": baseline["semantic_digest"],
        "finished_at": baseline["finished_at"],
        "metrics": {metric["id"]: metric for metric in baseline["metrics"]},
    }


def validate_reproduction(report, evidence_dir, contract, baseline, contract_hash):
    reject_unknown(report, {"schema_version", "phase", "contract_sha256", "kind", "operator", "session_id",
                            "started_at", "semantic_digest", "runs", "metrics"},
                   "reproduction-report")
    req(report.get("schema_version") == "darling.p006.reproduction-report.v1", "reproduction-report.schema_version")
    req(report.get("phase") == "P006", "reproduction-report.phase")
    req(report.get("contract_sha256") == contract_hash, "reproduction-report.contract_sha256")
    kind = report.get("kind")
    req(kind in contract["reproduction_policy"]["accepted_kinds"], "reproduction-report.kind")
    operator = s(report.get("operator"), "reproduction-report.operator")
    session_id = s(report.get("session_id"), "reproduction-report.session_id")
    started = parse_time(report.get("started_at"), "reproduction-report.started_at")
    req(started > parse_time(baseline["finished_at"], "baseline.finished_at"),
        "reproduction-report.started_at: must follow the baseline")
    digest(report.get("semantic_digest"), "reproduction-report.semantic_digest")
    req(report["semantic_digest"] == baseline["semantic_digest"],
        "reproduction-report: semantic digest does not match the baseline")
    if kind == "second_operator":
        req(operator != baseline["operator"], "reproduction-report: same operator is not independent")
    else:
        req(session_id != baseline["session_id"], "reproduction-report: clean session reuses the baseline session")
    runs = report.get("runs")
    req(isinstance(runs, list) and len(runs) >= 1, "reproduction-report.runs")
    for index, run in enumerate(runs):
        where = f"reproduction-report.runs[{index}]"
        reject_unknown(run, {"id", "semantic_digest", "transcript"}, where)
        s(run.get("id"), f"{where}.id")
        req(digest(run.get("semantic_digest"), f"{where}.semantic_digest") == baseline["semantic_digest"],
            f"{where}: semantic digest does not match the baseline")
        artifact_ok(evidence_dir, run.get("transcript"), f"{where}.transcript")
    metrics = validate_metric_set(report.get("metrics"), contract["baseline_policy"], "reproduction-report.metrics")
    for mid, metric in metrics.items():
        reference = baseline["metrics"][mid]["median"]
        relative = abs(metric["median"] - reference) / reference if reference else float("inf")
        limit = next(item["max_relative_spread"] for item in contract["baseline_policy"]["metrics"] if item["id"] == mid)
        req(relative <= limit + 1e-12, f"reproduction-report.metrics.{mid}: median differs by {relative:.6f}")
    return {"operator": operator, "session_id": session_id, "kind": kind,
            "semantic_digest": report["semantic_digest"]}


def evaluate(root: Path, contract_path: Path, evidence_dir: Path):
    report = {
        "schema_version": SCHEMA,
        "phase": "P006",
        "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "repository": None,
        "commit": None,
        "run_id": None,
        "run_attempt": None,
        "job": None,
        "contract": {"path": contract_path.name, "sha256": None},
        "criteria": {},
        "summary": {"pass": 0, "blocked": 0, "fail": 0},
        "status": None,
        "exit_code": None,
        "workloads": [],
        "coverage": {},
        "baseline": None,
        "reproduction": None,
    }
    try:
        contract = load_contract(contract_path)
        contract_hash = sha256_file(contract_path)
        report["contract"]["sha256"] = contract_hash
        workloads = load_specs(contract_path.parent / "specs", contract)
    except E as exc:
        report["criteria"]["workload-completeness"] = {"status": "FAIL", "reason_codes": ["CONTRACT_INVALID"], "summary": str(exc), "evidence": []}
        report["criteria"]["mandatory-feature-coverage"] = {"status": "FAIL", "reason_codes": ["CONTRACT_INVALID"], "summary": str(exc), "evidence": []}
        report["criteria"]["intel-baseline-three-repeats"] = {"status": "FAIL", "reason_codes": ["CONTRACT_INVALID"], "summary": "contract cannot be evaluated", "evidence": []}
        report["criteria"]["independent-reproduction"] = {"status": "FAIL", "reason_codes": ["CONTRACT_INVALID"], "summary": "contract cannot be evaluated", "evidence": []}
        return finish(report)

    report["contract"]["sha256"] = contract_hash
    report["workloads"] = [
        {"id": workload["id"], "title": workload["title"], "steps": len(workload["steps"]),
         "expected_outputs": len(workload["expected_outputs"]),
         "feature_categories": workload["feature_categories"], "fixtures": workload["fixtures"]}
        for workload in workloads
    ]

    mapped, missing = coverage(contract, workloads)
    report["coverage"] = {
        "required": list(MANDATORY_CATEGORIES),
        "mapped": {category: ids for category, ids in sorted(mapped.items())},
        "unmapped": missing,
        "p069_obligations": [
            {"id": category["id"], "obligation": category["obligation"]}
            for category in contract["feature_categories"] if category["applies_to"] == "p069"
        ],
    }
    report["criteria"]["workload-completeness"] = {
        "status": "PASS",
        "reason_codes": [],
        "summary": f"{len(workloads)} workloads each have fixed fixtures, at least six exact steps, expected outputs and a reset",
        "evidence": [f"workload:{workload['id']}" for workload in workloads],
    }
    report["criteria"]["mandatory-feature-coverage"] = {
        "status": "PASS" if not missing else "FAIL",
        "reason_codes": [] if not missing else ["MANDATORY_CATEGORY_UNMAPPED"],
        "summary": "all 19 mandatory Intel categories map to workloads" if not missing else f"unmapped: {missing}",
        "evidence": [f"category:{category}" for category in MANDATORY_CATEGORIES],
    }

    reference_status = None
    status_path = evidence_dir / "reference-status.json"
    if status_path.is_file():
        try:
            reference_status = strict_json(status_path, "reference-status")
        except E:
            reference_status = None
    baseline_report_path = evidence_dir / "reference-report.json"
    if not baseline_report_path.is_file():
        blocked = bool(reference_status and reference_status.get("status") == "BLOCKED"
                       and "baseline-three-repeat-intel" in reference_status.get("blocked_criteria", []))
        report["criteria"]["intel-baseline-three-repeats"] = {
            "status": "BLOCKED" if blocked else "FAIL",
            "reason_codes": ["BASELINE_NOT_COLLECTED"] if blocked else ["BASELINE_REPORT_MISSING"],
            "summary": "no Intel baseline evidence exists; three-repeat semantic matching is not claimed" if blocked
                       else "reference-status.json must record BLOCKED for the baseline criterion when no report exists",
            "evidence": ["docs/compat/logic-pro/evidence/P006/reference-status.json"] if blocked else [],
        }
        report["baseline"] = {"status": "NOT_COLLECTED", "runs": 0,
                              "reason": reference_status.get("reason") if blocked else None}
        report["criteria"]["independent-reproduction"] = {
            "status": "BLOCKED" if blocked else "FAIL",
            "reason_codes": ["REPRODUCTION_NOT_COLLECTED"] if blocked else ["BASELINE_REPORT_MISSING"],
            "summary": "no second-operator or clean-session record exists; reproduction is not claimed" if blocked
                       else "reproduction cannot be evaluated without a baseline",
            "evidence": ["docs/compat/logic-pro/evidence/P006/reference-status.json"] if blocked else [],
        }
        return finish(report)

    try:
        baseline = validate_baseline(strict_json(baseline_report_path, "reference-report"),
                                     evidence_dir, contract, contract_hash)
        report["criteria"]["intel-baseline-three-repeats"] = {
            "status": "PASS",
            "reason_codes": [],
            "summary": "three distinct runs, identical semantic digest, recomputed metric ranges within the frozen limits",
            "evidence": ["reference-report", "run transcripts", "metric samples"],
        }
        report["baseline"] = {"status": "PASS", "runs": 3, "semantic_digest": baseline["semantic_digest"],
                              "metrics": sorted(baseline["metrics"])}
    except E as exc:
        report["criteria"]["intel-baseline-three-repeats"] = {
            "status": "FAIL", "reason_codes": ["BASELINE_INVALID"], "summary": str(exc), "evidence": [],
        }
        report["baseline"] = {"status": "FAIL", "runs": 0, "reason": str(exc)}
        report["criteria"]["independent-reproduction"] = {
            "status": "FAIL", "reason_codes": ["BASELINE_INVALID"],
            "summary": "reproduction cannot be accepted against an invalid baseline", "evidence": [],
        }
        return finish(report)

    reproduction_path = evidence_dir / "reproduction-report.json"
    if not reproduction_path.is_file():
        report["criteria"]["independent-reproduction"] = {
            "status": "BLOCKED", "reason_codes": ["REPRODUCTION_NOT_COLLECTED"],
            "summary": "baseline exists but no second-operator or clean-session reproduction record exists",
            "evidence": [],
        }
        report["reproduction"] = {"status": "NOT_COLLECTED"}
        return finish(report)
    try:
        reproduction = validate_reproduction(strict_json(reproduction_path, "reproduction-report"),
                                             evidence_dir, contract, baseline, contract_hash)
        report["criteria"]["independent-reproduction"] = {
            "status": "PASS", "reason_codes": [],
            "summary": f"{reproduction['kind']} reproduced the baseline semantic result and metric ranges",
            "evidence": ["reproduction-report", "operator/session separation", "reproduced metrics"],
        }
        report["reproduction"] = reproduction
    except E as exc:
        report["criteria"]["independent-reproduction"] = {
            "status": "FAIL", "reason_codes": ["REPRODUCTION_INVALID"], "summary": str(exc), "evidence": [],
        }
        report["reproduction"] = {"status": "FAIL", "reason": str(exc)}
    return finish(report)


def finish(report):
    for criterion_id, _ in CRITERIA:
        req(criterion_id in report["criteria"], f"internal: missing criterion {criterion_id}")
    statuses = [report["criteria"][criterion_id]["status"] for criterion_id, _ in CRITERIA]
    report["summary"] = {
        "pass": statuses.count("PASS"),
        "blocked": statuses.count("BLOCKED"),
        "fail": statuses.count("FAIL"),
    }
    if "FAIL" in statuses:
        report["status"], report["exit_code"] = "FAIL", 1
    elif "BLOCKED" in statuses:
        report["status"], report["exit_code"] = "BLOCKED", 3
    else:
        report["status"], report["exit_code"] = "PASS", 0
    return report


def render_markdown(report):
    lines = [
        "# P006 reference-Mac evidence gate",
        "",
        f"**Verdict:** `{report['status']}` (exit {report['exit_code']})",
        "",
        f"Contract: `{report['contract']['sha256']}`",
        "",
        "| Criterion | Status | Reason |",
        "| --- | --- | --- |",
    ]
    for criterion_id, title in CRITERIA:
        item = report["criteria"][criterion_id]
        reason = item["summary"].replace("|", "\\|")
        lines.append(f"| {criterion_id} | **{item['status']}** | {reason} |")
    lines += ["", "## Mandatory Intel feature coverage", "", "| Category | Workloads |", "| --- | --- |"]
    for category, ids in report["coverage"].get("mapped", {}).items():
        lines.append(f"| {category} | {', '.join(ids) if ids else 'UNMAPPED'} |")
    lines += ["", "## P069 obligations (not Intel pass criteria)", ""]
    for item in report["coverage"].get("p069_obligations", []):
        lines.append(f"- `{item['id']}`: {item['obligation']}")
    if report.get("baseline"):
        lines += ["", "## Baseline", "", f"- Status: `{report['baseline'].get('status')}`",
                  f"- Runs: {report['baseline'].get('runs')}"]
        if report["baseline"].get("semantic_digest"):
            lines.append(f"- Semantic digest: `{report['baseline']['semantic_digest']}`")
        if report["baseline"].get("reason"):
            lines.append(f"- Reason: {report['baseline']['reason']}")
    lines += ["", "## Workloads", "", "| Workload | Steps | Expected outputs | Categories |", "| --- | --- | --- | --- |"]
    for workload in report["workloads"]:
        lines.append(f"| {workload['id']} | {workload['steps']} | {workload['expected_outputs']} | {', '.join(workload['feature_categories'])} |")
    lines += ["", "The static criteria are evaluated from committed bytes. The two reference criteria remain BLOCKED until a real Intel Mac baseline and an independent reproduction exist; no launch, timing, audio or ARM result is inferred from this report.", ""]
    return "\n".join(lines)


def write_json(path: Path, payload):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def fake_baseline(evidence_dir: Path, contract_hash: str, *, arch="x86_64", run_count=3,
                  digests=("a" * 64, "a" * 64, "a" * 64), samples=(10.0, 10.2, 9.9)):
    transcripts = evidence_dir / "transcripts"
    transcripts.mkdir(parents=True, exist_ok=True)
    runs = []
    for index in range(1, run_count + 1):
        transcript = transcripts / f"run-{index}.log"
        transcript.write_text(f"distinct P006 synthetic fixture run {index}\n", encoding="utf-8")
        runs.append({
            "index": index,
            "id": f"run-{index}",
            "started_at": f"2026-11-07T12:0{index}:00Z",
            "finished_at": f"2026-11-07T12:0{index}:30Z",
            "semantic_digest": digests[index - 1],
            "transcript": {"path": f"transcripts/run-{index}.log", "sha256": sha256_file(transcript)},
        })
    metrics = [
        make_metric(item["id"], samples, item["unit"])
        for item in [
            {"id": "cold_launch_seconds", "unit": "s"},
            {"id": "warm_launch_seconds", "unit": "s"},
            {"id": "project_open_seconds", "unit": "s"},
            {"id": "offline_bounce_realtime_factor", "unit": "ratio"},
            {"id": "peak_resident_bytes", "unit": "bytes"},
        ]
    ]
    return {
        "schema_version": "darling.p006.reference-report.v1",
        "phase": "P006",
        "contract_sha256": contract_hash,
        "lab": {
            "hardware": {"arch": arch, "cpu_brand": "Intel Core i9-9880H",
                         "rosetta_translated": False, "arm64_capable": False},
            "os": {"version": "14.6", "build": "23G80"},
            "application": {"version": "11.2.2", "build": "6387"},
            "binding": {"commit": "b" * 40, "run_id": "12345"},
            "operator": "operator-a",
            "session_id": "session-a",
        },
        "baseline": {
            "started_at": "2026-11-07T12:01:00Z",
            "finished_at": "2026-11-07T12:03:30Z",
            "semantic_digest": digests[0],
            "runs": runs,
            "metrics": metrics,
        },
    }


def fake_reproduction(evidence_dir: Path, contract_hash: str, baseline, *, operator="operator-b",
                      semantic_digest="a" * 64):
    transcript = evidence_dir / "transcripts" / "reproduction.log"
    transcript.parent.mkdir(parents=True, exist_ok=True)
    transcript.write_text("independent P006 synthetic reproduction transcript\n", encoding="utf-8")
    return {
        "schema_version": "darling.p006.reproduction-report.v1",
        "phase": "P006",
        "contract_sha256": contract_hash,
        "kind": "second_operator",
        "operator": operator,
        "session_id": "session-b",
        "started_at": "2026-11-07T13:00:00Z",
        "semantic_digest": semantic_digest,
        "runs": [{"id": "repro-1", "semantic_digest": semantic_digest,
                  "transcript": {"path": "transcripts/reproduction.log", "sha256": sha256_file(transcript)}}],
        "metrics": [copy.deepcopy(metric) for metric in baseline["baseline"]["metrics"]],
    }


def self_test(root: Path, contract_path: Path):
    results = []
    real = evaluate(root, contract_path, root / "docs/compat/logic-pro/evidence/P006")
    results.append({
        "id": "honest-blocked-state",
        "expected": "BLOCKED with workload-completeness and mandatory-feature-coverage PASS",
        "observed": real["status"],
        "rejected_reasons": [],
        "passed": (real["status"] == "BLOCKED"
                   and real["criteria"]["workload-completeness"]["status"] == "PASS"
                   and real["criteria"]["mandatory-feature-coverage"]["status"] == "PASS"
                   and real["criteria"]["intel-baseline-three-repeats"]["status"] == "BLOCKED"
                   and real["criteria"]["independent-reproduction"]["status"] == "BLOCKED"),
    })

    contract = load_contract(contract_path)
    contract_hash = sha256_file(contract_path)

    def fresh():
        temp = Path(tempfile.mkdtemp(prefix="p006-self-test-"))
        target = temp / "workloads"
        shutil.copytree(contract_path.parent, target)
        (temp / "evidence").mkdir(parents=True)
        return temp, target / "contract.json", temp / "evidence"

    def mutate_contract(mutator):
        temp, path, evidence = fresh()
        payload = strict_json(path, "contract")
        mutator(payload)
        path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
        return temp, path, evidence

    def mutate_specs(mutator):
        temp, path, evidence = fresh()
        for spec_path in sorted((path.parent / "specs").glob("*.json")):
            payload = strict_json(spec_path, spec_path.name)
            changed = mutator(payload)
            spec_path.write_text(json.dumps(changed, indent=2) + "\n", encoding="utf-8")
        # A self-test mutation simulates a reviewed contract that pins the
        # mutated specs; the real contract still pins the committed bytes.
        contract_payload = strict_json(path, "contract")
        contract_payload["spec_files"] = [
            {"path": f"specs/{spec_path.name}", "sha256": sha256_file(spec_path)}
            for spec_path in sorted((path.parent / "specs").glob("*.json"))
        ]
        path.write_text(json.dumps(contract_payload, indent=2) + "\n", encoding="utf-8")
        return temp, path, evidence

    def control(control_id, expected, result, needle):
        summary = " | ".join(result["criteria"][key]["summary"] for key in
                             ("workload-completeness", "mandatory-feature-coverage",
                              "intel-baseline-three-repeats", "independent-reproduction"))
        passed = result["status"] == "FAIL" and needle.lower() in summary.lower()
        results.append({"id": control_id, "expected": expected, "observed": result["status"],
                        "rejected_reasons": [needle], "passed": passed})

    temp, path, evidence = mutate_contract(
        lambda payload: payload["fixtures"][0].__setitem__("sha256", "0" * 64)
    )
    control("altered-fixture-hash", "FAIL on a fixture hash mismatch", evaluate(temp, path, evidence), "fixture hash differs")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = mutate_specs(
        lambda payload: [workload["steps"].__setitem__(0, " ") or workload for workload in payload]
    )
    control("empty-workload-step", "FAIL on an empty exact step", evaluate(temp, path, evidence), "steps[0]")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = mutate_specs(
        lambda payload: [workload["expected_outputs"][0].__setitem__("expected", "TBD") or workload for workload in payload]
    )
    control("placeholder-output", "FAIL on a placeholder expected output", evaluate(temp, path, evidence), "placeholder")
    shutil.rmtree(temp, ignore_errors=True)

    def remap_editing(payload):
        for workload in payload:
            if workload["id"].startswith("W05-"):
                workload["feature_categories"] = ["save-recovery"]
        return payload

    temp, path, evidence = mutate_specs(remap_editing)
    control("unmapped-mandatory-category", "FAIL on a missing mandatory category workload",
            evaluate(temp, path, evidence), "unmapped")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = fresh()
    write_json(evidence / "reference-report.json", fake_baseline(evidence, contract_hash, run_count=2))
    control("two-run-baseline", "FAIL on fewer than three runs", evaluate(temp, path, evidence), "exactly three")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = fresh()
    write_json(evidence / "reference-report.json",
               fake_baseline(evidence, contract_hash, digests=("a" * 64, "b" * 64, "a" * 64)))
    control("semantic-mismatch", "FAIL when repeat semantic digests differ", evaluate(temp, path, evidence), "semantic results differ")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = fresh()
    write_json(evidence / "reference-report.json", fake_baseline(evidence, contract_hash, arch="arm64"))
    control("arm-baseline", "FAIL on a non-Intel baseline", evaluate(temp, path, evidence), "hardware.arch")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = fresh()
    write_json(evidence / "reference-report.json",
               fake_baseline(evidence, contract_hash, samples=(1.0, 50.0, 1.0)))
    control("unstable-metric-range", "FAIL when a metric range exceeds its frozen limit",
            evaluate(temp, path, evidence), "relative spread")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = fresh()
    baseline = fake_baseline(evidence, contract_hash, samples=(10.0, 10.2, 9.9))
    write_json(evidence / "reference-report.json", baseline)
    write_json(evidence / "reproduction-report.json", fake_reproduction(evidence, contract_hash, baseline))
    passed = evaluate(temp, path, evidence)
    results.append({"id": "valid-synthetic-baseline-and-reproduction",
                    "expected": "PASS when every recomputed requirement holds",
                    "observed": passed["status"], "rejected_reasons": [],
                    "passed": passed["status"] == "PASS"})
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = fresh()
    baseline = fake_baseline(evidence, contract_hash, samples=(10.0, 10.2, 9.9))
    write_json(evidence / "reference-report.json", baseline)
    write_json(evidence / "reproduction-report.json",
               fake_reproduction(evidence, contract_hash, baseline, operator="operator-a"))
    control("same-operator-reproduction", "FAIL when the reproduction uses the baseline operator",
            evaluate(temp, path, evidence), "same operator")
    shutil.rmtree(temp, ignore_errors=True)

    temp, path, evidence = fresh()
    baseline = fake_baseline(evidence, contract_hash, samples=(10.0, 10.2, 9.9))
    write_json(evidence / "reference-report.json", baseline)
    write_json(evidence / "reproduction-report.json",
               fake_reproduction(evidence, contract_hash, baseline, semantic_digest="c" * 64))
    control("reproduction-semantic-mismatch", "FAIL when reproduction does not match the baseline",
            evaluate(temp, path, evidence), "does not match")
    shutil.rmtree(temp, ignore_errors=True)

    status = "PASS" if all(item["passed"] for item in results) else "FAIL"
    return {"schema_version": SELF_TEST_SCHEMA, "status": status, "controls": results}


def main(argv=None):
    parser = argparse.ArgumentParser(description="Fail-closed P006 reference-Mac evidence gate")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--contract", type=Path)
    parser.add_argument("--evidence", type=Path)
    parser.add_argument("--output-json", type=Path)
    parser.add_argument("--output-markdown", type=Path)
    parser.add_argument("--repository")
    parser.add_argument("--commit")
    parser.add_argument("--run-id")
    parser.add_argument("--run-attempt")
    parser.add_argument("--job")
    parser.add_argument("--expected-contract-sha256")
    parser.add_argument("--expected-checker-sha256")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args(argv)

    root = args.root.resolve()
    contract_path = (args.contract or root / "tests/compat/logic-pro/workloads/contract.json").resolve()
    evidence_dir = (args.evidence or root / "docs/compat/logic-pro/evidence/P006").resolve()

    if args.self_test:
        result = self_test(root, contract_path)
        if args.output_json:
            write_json(args.output_json, result)
        print(json.dumps(result, indent=2, sort_keys=True))
        return 0 if result["status"] == "PASS" else 1

    report = evaluate(root, contract_path, evidence_dir)
    report["repository"] = args.repository
    report["commit"] = args.commit
    report["run_id"] = args.run_id
    report["run_attempt"] = args.run_attempt
    report["job"] = args.job

    if args.expected_contract_sha256:
        actual = sha256_file(contract_path)
        if actual != args.expected_contract_sha256:
            report["criteria"]["workload-completeness"]["status"] = "FAIL"
            report["criteria"]["workload-completeness"]["reason_codes"].append("CONTRACT_HASH_MISMATCH")
            report["criteria"]["workload-completeness"]["summary"] = (
                f"contract hash {actual} differs from CI-anchored {args.expected_contract_sha256}")
            report = finish(report)
    if args.expected_checker_sha256:
        actual = sha256_file(Path(__file__).resolve())
        if actual != args.expected_checker_sha256:
            report["criteria"]["workload-completeness"]["status"] = "FAIL"
            report["criteria"]["workload-completeness"]["reason_codes"].append("CHECKER_HASH_MISMATCH")
            report["criteria"]["workload-completeness"]["summary"] = (
                f"checker hash {actual} differs from CI-anchored {args.expected_checker_sha256}")
            report = finish(report)

    if args.output_json:
        write_json(args.output_json, report)
    if args.output_markdown:
        args.output_markdown.parent.mkdir(parents=True, exist_ok=True)
        args.output_markdown.write_text(render_markdown(report), encoding="utf-8")
    print(json.dumps({"status": report["status"], "exit_code": report["exit_code"],
                      "summary": report["summary"]}, sort_keys=True))
    return report["exit_code"]


if __name__ == "__main__":
    sys.exit(main())
