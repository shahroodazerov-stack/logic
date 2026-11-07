#!/usr/bin/env python3
"""Fail-closed P005 gate: freeze an Intel Logic target, never invent a launch.

Exit codes: 0 PASS, 1 FAIL, 3 BLOCKED. The gate reads committed metadata only;
the proprietary bundle is never executed and is never committed.
"""
from __future__ import annotations
import argparse, hashlib, json, os, re, sys
from datetime import datetime, timezone
from pathlib import Path

SCHEMA = "darling.p005.gate-report.v1"
CONTRACT_SCHEMA = "darling.p005.contract.v1"
CRITERIA = ["target-identity","macho-inventory","newest-eligible","reference-intel-launch",
            "channel-os-architecture-reconciliation","arm-provisional","p004-preserved","gate-self-integrity"]
REQUIRED_FILES = ["manifest","targets","target_selection","candidate_comparison","reference_launch","arm_provisional"]
HEX = re.compile(r"[0-9a-f]{64}\Z")
COMMIT = re.compile(r"[0-9a-f]{40}\Z")
SAFE = re.compile(r"[A-Za-z0-9._ +@()#&,;=!~/\[\]-]+\Z")

class E(ValueError):
    pass

def req(c, m):
    if not c: raise E(m)

def s(v, w, n=1):
    req(isinstance(v, str) and len(v.strip()) >= n, f"{w}: missing or empty string")
    return v.strip()

def i(v, w, m=0):
    req(type(v) is int and v >= m, f"{w}: expected integer >= {m}, got {v!r}")
    return v

def h(v, w):
    req(isinstance(v, str) and HEX.fullmatch(v) is not None, f"{w}: expected lowercase 64-hex, got {v!r}")
    return v

def p(v, w):
    t = s(v, w)
    req("\\" not in t and "\x00" not in t, f"{w}: unsafe path")
    req(not t.startswith("/") and re.match(r"^[A-Za-z]:", t) is None, f"{w}: absolute path")
    req(all(x not in ("", ".", "..") for x in t.split("/")), f"{w}: unsafe path segment")
    req(SAFE.fullmatch(t) is not None, f"{w}: unexpected path characters")
    return t

def read(path, w):
    req(path.is_file() and not path.is_symlink(), f"{w}: missing regular file {path}")
    data = path.read_bytes()
    req(data, f"{w}: empty file {path}")
    try: text = data.decode("utf-8")
    except UnicodeDecodeError as exc: raise E(f"{w}: invalid UTF-8: {exc}")
    req("\x00" not in text, f"{w}: NUL byte")
    try: obj = json.loads(text)
    except ValueError as exc: raise E(f"{w}: invalid JSON: {exc}")
    req(isinstance(obj, dict), f"{w}: top-level object required")
    return obj, data

def sha(data): return hashlib.sha256(data).hexdigest()

def shafile(path):
    d = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""): d.update(chunk)
    return d.hexdigest()

def ver(v, w):
    t = s(v, w); parts = t.split(".")
    req(1 <= len(parts) <= 4 and all(x.isdigit() for x in parts), f"{w}: dotted numeric version required")
    return tuple(int(x) for x in parts)

def scan(v, w="arm"):
    if isinstance(v, dict):
        for k, x in v.items():
            kk = str(k).lower()
            req(not (x is True and ("verified" in kk or "verification" in kk)), f"{w}.{k}: provisional ARM claims verification")
            scan(x, f"{w}.{k}")
    elif isinstance(v, list):
        for n, x in enumerate(v): scan(x, f"{w}[{n}]")

def check_manifest(m, c, root):
    x = c["expected"]
    req(m.get("schema") == "darling.p005.macho-inventory.v1", "manifest.schema")
    req(m.get("phase") == "P005", "manifest.phase")
    tool = m.get("tool"); req(isinstance(tool, dict), "manifest.tool")
    req(tool.get("name") == "inspect_logic_bundle.py", "manifest.tool.name")
    req(tool.get("sha256") == x["tool_sha256"], "manifest.tool.sha256")
    tp = root / "tools/compat/logic-pro/inspect_logic_bundle.py"
    req(tp.is_file() and shafile(tp) == x["tool_sha256"], "committed inspector hash differs")
    a = m.get("artifact"); req(isinstance(a, dict), "manifest.artifact")
    req(a.get("sha256") == x["artifact_sha256"], "manifest artifact SHA-256")
    req(a.get("size_bytes") == x["artifact_size_bytes"], "manifest artifact size")
    s(a.get("acquisition"), "manifest.artifact.acquisition", 10)
    z = m.get("summary"); req(isinstance(z, dict), "manifest.summary")
    for k in ("mach_o_count","file_count","directory_count","symlink_count","total_file_bytes","x86_64_count","arm64_count"):
        req(z.get(k) == x[k], f"manifest.summary.{k} does not match the frozen contract")
    req(z.get("non_universal") == [], "manifest.summary.non_universal")
    req(z.get("non_macos_platforms") == [], "manifest.summary.non_macos_platforms")
    req(z.get("special_count") == 0, "manifest.summary.special_count")
    req(z.get("tree_sha256") == x["tree_sha256"], "manifest.summary.tree_sha256")
    req(z.get("arch_counts") == {"arm64":75,"x86_64":75}, "manifest arch counts")
    req(z.get("platform_counts") == {"macCatalyst":2,"macOS":148}, "manifest platform counts")
    b = m.get("bundle"); req(isinstance(b, dict), "manifest.bundle")
    bi = b.get("info"); req(isinstance(bi, dict), "manifest.bundle.info")
    req(bi.get("bundle_id") == x["bundle_id"], "bundle id")
    req(bi.get("short_version") == x["version"], "bundle version")
    req(bi.get("build_version") == x["build"], "bundle build")
    req(bi.get("minimum_os") == x["minimum_os"], "bundle minimum OS")
    req(bi.get("executable") == "Logic Pro", "bundle executable")
    sf = b.get("support_files"); req(isinstance(sf, dict), "manifest.bundle.support_files")
    rec = sf.get("Contents/_MASReceipt/receipt"); req(isinstance(rec, dict), "receipt record")
    req(rec.get("present") is True and rec.get("size") == x["receipt_size_bytes"], "receipt must be present and zero bytes")
    sig = sf.get("Contents/_CodeSignature/CodeResources"); req(isinstance(sig, dict) and sig.get("present") is True, "CodeResources missing")
    i(sig.get("size"), "signature size", 1)
    rows = m.get("mach_o"); req(isinstance(rows, list) and len(rows) == x["mach_o_count"], "manifest.mach_o count")
    seen = set(); nx = na = ne = 0; mins = {"x86_64": [], "arm64": []}; main = False
    for n, row in enumerate(rows):
        w = f"manifest.mach_o[{n}]"; req(isinstance(row, dict), f"{w}: object")
        path = p(row.get("path"), f"{w}.path"); req(path.startswith("Logic Pro.app/"), f"{w}: outside bundle")
        req(path not in seen, f"{w}: duplicate {path}"); seen.add(path)
        h(row.get("sha256"), f"{w}.sha256"); i(row.get("size"), f"{w}.size", 1)
        req(row.get("errors") == [], f"{w}.errors"); fat = row.get("fat")
        req(isinstance(fat, dict) and fat.get("count") == 2, f"{w}: two-slice universal binary required")
        parts = row.get("slices"); req(isinstance(parts, list) and len(parts) == 2, f"{w}: exactly two slices")
        archs = set()
        for j, q in enumerate(parts):
            ww = f"{w}.slices[{j}]"; req(isinstance(q, dict), f"{ww}: object")
            arch = q.get("arch"); req(arch in ("x86_64","arm64","arm64e"), f"{ww}.arch")
            archs.add(arch)
            req(re.fullmatch(r"0x[0-9a-f]+", str(q.get("cputype",""))) is not None, f"{ww}.cputype")
            req(re.fullmatch(r"0x[0-9a-f]+", str(q.get("cpusubtype",""))) is not None, f"{ww}.cpusubtype")
            bv = q.get("build_version"); req(isinstance(bv, dict), f"{ww}.build_version")
            mn = ver(bv.get("minos"), f"{ww}.minos")
            req(bv.get("platform") in c["allowed_platforms"], f"{ww}.platform")
            req(ver(bv.get("sdk"), f"{ww}.sdk") > (0,), f"{ww}.sdk")
            cs = q.get("code_signature"); req(isinstance(cs, dict), f"{ww}.code_signature")
            ps = cs.get("parsed"); req(isinstance(ps, dict), f"{ww}.parsed")
            ds = ps.get("code_directories"); req(isinstance(ds, list) and ds, f"{ww}: no code directory")
            for d in ds:
                req(isinstance(d, dict), f"{ww}: malformed code directory")
                req(d.get("team_id") == x["team_id"], f"{ww}: Team ID")
                s(d.get("identifier"), f"{ww}.identifier"); h(d.get("cdhash_sha256"), f"{ww}.cdhash_sha256")
            if bv.get("platform") == "macOS" and arch in mins: mins[arch].append(mn)
        req(archs == {"x86_64","arm64"}, f"{w}: x86_64 + arm64 required")
        nx += "x86_64" in archs; na += "arm64" in archs; ne += "arm64e" in archs
        if path == x["main_executable_path"]:
            main = True; req(row.get("sha256") == x["main_executable_sha256"], "main executable hash")
            by = {q["arch"]: q for q in parts}
            req(by["x86_64"]["code_signature"]["parsed"]["code_directories"][0]["cdhash_sha256"] == x["main_x86_64_cdhash_sha256"], "main x86_64 cdhash")
            req(by["arm64"]["code_signature"]["parsed"]["code_directories"][0]["cdhash_sha256"] == x["main_arm64_cdhash_sha256"], "main arm64 cdhash")
    req(main, "pinned main executable absent")
    req(nx == x["x86_64_count"] and na == x["arm64_count"] and ne == x["arm64e_count"], "architecture counts")
    req(ne == 0, "arm64e must not appear")
    for arch, vals in mins.items():
        req(vals, f"no macOS {arch} slices")
        req(max(vals) == ver(x[f"maximum_macos_{arch}_minimum_os"], "expected minimum"), f"maximum {arch} macOS floor")
    return "PASS", "75/75 universal Mach-O items, 75 x86_64 + 75 arm64 slices, 2 macCatalyst, max macOS 14.4.0, zero arm64e"

def check_targets(t, c, root):
    x = c["expected"]
    req(t.get("schema") == "darling.p005.targets.v1", "targets.schema")
    req(t.get("phase") == "P005", "targets.phase")
    req(t.get("selected_target") == x["selected_candidate"], "targets.selected_target")
    req(t.get("latest_verified_is_provisional") is True, "targets.latest_verified_is_provisional")
    s(t.get("provisional_reason"), "targets.provisional_reason", 40)
    q = t.get("selected"); req(isinstance(q, dict), "targets.selected")
    for k in ("version","build","bundle_id","minimum_os","tree_sha256"):
        req(q.get(k) == x[k], f"targets.selected.{k}")
    req(q.get("id") == x["selected_candidate"], "targets.selected.id")
    req(q.get("x86_64_code_items") == x["x86_64_count"], "targets.selected.x86_64_code_items")
    req(q.get("arm64_code_items") == x["arm64_count"], "targets.selected.arm64_code_items")
    req(q.get("mach_o_code_items") == x["mach_o_count"], "targets.selected.mach_o_code_items")
    req(q.get("file_count") == x["file_count"], "targets.selected.file_count")
    req(q.get("non_universal_code_items") == 0, "targets.selected.non_universal_code_items")
    req(q.get("arm64e_code_items") == x["arm64e_count"], "targets.selected.arm64e_code_items")
    a = q.get("artifact"); req(isinstance(a, dict), "targets.selected.artifact")
    req(a.get("sha256") == x["artifact_sha256"] and a.get("size_bytes") == x["artifact_size_bytes"], "targets artifact")
    ap = q.get("apfs_partition"); req(isinstance(ap, dict) and ap.get("sha256") == x["apfs_partition_sha256"], "targets APFS")
    me = q.get("main_executable"); req(isinstance(me, dict), "targets.main_executable")
    req(me.get("path") == x["main_executable_path"] and me.get("sha256") == x["main_executable_sha256"], "targets main executable")
    sl = me.get("slices"); req(isinstance(sl, dict), "targets main slices")
    req(sl.get("x86_64", {}).get("cdhash_sha256") == x["main_x86_64_cdhash_sha256"], "targets x86_64 cdhash")
    req(sl.get("arm64", {}).get("cdhash_sha256") == x["main_arm64_cdhash_sha256"], "targets arm64 cdhash")
    rows = t.get("candidates"); req(isinstance(rows, list) and len(rows) == 3, "targets.candidates")
    by = {}
    for n, row in enumerate(rows):
        req(isinstance(row, dict), f"targets.candidates[{n}]")
        cid = s(row.get("id"), f"targets.candidates[{n}].id"); req(cid not in by, "duplicate candidate"); by[cid] = row
        s(row.get("reason"), f"targets.candidates[{n}].reason", 20)
    req(set(by) == {x["excluded_candidate"],x["unverified_candidate"],x["selected_candidate"]}, "targets candidate ids")
    req(by[x["unverified_candidate"]].get("status") == "not-acquired-unverified", "12.4 status")
    req(by[x["unverified_candidate"]].get("architecture") == "not inspected", "12.4 architecture")
    req(by[x["excluded_candidate"]].get("status") == "excluded-by-vendor-requirement", "13.0 status")
    req(by[x["excluded_candidate"]].get("architecture") == "not inspected", "13.0 architecture")
    req(by[x["selected_candidate"]].get("status") == "selected-verified-x86_64", "selected status")
    e = t.get("evidence"); req(isinstance(e, dict), "targets.evidence")
    req(e.get("manifest", {}).get("sha256") == x["manifest_sha256"], "targets manifest hash")
    req(e.get("p004_acceptance", {}).get("sha256") == c["predecessor"]["acceptance_sha256"], "targets P004 hash")
    req(e.get("reference_launch", {}).get("status") == "BLOCKED", "targets reference status")
    req(e.get("arm_provisional", {}).get("owner") == x["arm_owner"], "targets ARM owner")
    r = t.get("reconciliation"); req(isinstance(r, dict), "targets.reconciliation")
    for k in ("channel","os","architecture","features"):
        req(isinstance(r.get(k), dict), f"targets.reconciliation.{k}")
        s(r[k].get("note"), f"targets.reconciliation.{k}.note", 20)
    req(r["channel"].get("mas_receipt_bytes") == x["receipt_size_bytes"], "channel receipt size")
    req(r["channel"].get("receipt_chain_verified") is False, "receipt chain claim")
    req(r["os"].get("info_minimum") == x["minimum_os"], "OS Info.plist floor")
    req(r["os"].get("x86_64_slice_minimum") == x["maximum_macos_x86_64_minimum_os"], "OS x86_64 floor")
    req(r["os"].get("maximum_intel_macos") == "26.x", "OS Intel ceiling")
    ar = r["architecture"]
    req(ar.get("x86_64_code_items") == x["x86_64_count"] and ar.get("arm64_code_items") == x["arm64_count"], "architecture counts")
    req(ar.get("arm64e_code_items") == x["arm64e_count"] and ar.get("non_universal_code_items") == 0, "architecture exclusions")
    req(ar.get("mac_catalyst_slices") == x["mac_catalyst_slices"], "macCatalyst count")
    req(isinstance(r["features"].get("apple_silicon_only"), list) and len(r["features"]["apple_silicon_only"]) >= 3, "Apple-silicon-only features")
    rm = t.get("reference_mac"); req(isinstance(rm, dict) and rm.get("status") == "BLOCKED", "targets.reference_mac")
    s(rm.get("reason"), "targets.reference_mac.reason", 30)
    arm = t.get("arm_research"); req(isinstance(arm, dict), "targets.arm_research")
    req(arm.get("owner") == x["arm_owner"] and arm.get("status") == "provisional", "ARM hand-off")
    req(arm.get("binary_inspected") is False and arm.get("reference_hardware_available") is False, "ARM claims")
    req(isinstance(arm.get("known_unknowns"), list) and len(arm["known_unknowns"]) >= 5, "ARM unknowns")
    return "PASS", "artifact, APFS, tree, main executable and both cdhashes bind the selected 11.2.2 target"

def check_candidate(c, contract):
    x = contract["expected"]
    req(c.get("schema") == "darling.p005.candidate-comparison.v1", "candidate.schema")
    req(c.get("phase") == "P005", "candidate.phase")
    req(c.get("decision") == x["selected_candidate"], "candidate.decision")
    s(c.get("decision_rule"), "candidate.decision_rule", 60)
    rows = c.get("candidates"); req(isinstance(rows, list) and len(rows) == 3, "candidate.candidates")
    by = {}
    for n, row in enumerate(rows):
        req(isinstance(row, dict), f"candidate[{n}]")
        cid = s(row.get("id"), f"candidate[{n}].id"); req(cid not in by, "duplicate candidate"); by[cid] = row
    req(set(by) == {x["excluded_candidate"],x["unverified_candidate"],x["selected_candidate"]}, "candidate ids")
    sel = by[x["selected_candidate"]]
    req(sel.get("binary_inspected") is True and sel.get("verdict") == "selected-verified-x86_64", "selected candidate")
    req(sel.get("mach_o_count") == x["mach_o_count"] and sel.get("x86_64_count") == x["x86_64_count"], "selected counts")
    req(sel.get("arm64_count") == x["arm64_count"] and sel.get("non_universal") == 0, "selected exclusions")
    req(sel.get("intel_eligible") is True, "selected eligibility")
    un = by[x["unverified_candidate"]]
    req(un.get("binary_inspected") is False and un.get("intel_eligible") is None, "12.4 must remain unverified")
    req(un.get("verdict") == "not-acquired-unverified", "12.4 verdict")
    ex = by[x["excluded_candidate"]]
    req(ex.get("binary_inspected") is False and ex.get("intel_eligible") is False, "13.0 exclusion")
    req(ex.get("verdict") == "excluded-by-vendor-requirement", "13.0 verdict")
    conf = c.get("selected_confidence"); req(isinstance(conf, dict), "candidate.confidence")
    req(conf.get("newest_eligible_claim") == "provisional", "newest claim must be provisional")
    req(conf.get("reference_execution") == "blocked", "reference confidence")
    ev = c.get("evidence"); req(isinstance(ev, dict), "candidate.evidence")
    req(ev.get("manifest_sha256") == x["manifest_sha256"], "candidate manifest hash")
    req(ev.get("artifact_sha256") == x["artifact_sha256"] and ev.get("artifact_size_bytes") == x["artifact_size_bytes"], "candidate artifact")
    return "PASS", "11.2.2 selected as newest inspected; 12.4 unverified; 13.0 excluded by vendor requirement"

def check_reference(r, c):
    x = c["expected"]
    req(r.get("schema") == "darling.p005.reference-launch.v1" and r.get("phase") == "P005", "reference schema")
    req(r.get("target") == x["selected_candidate"], "reference target")
    st = r.get("status")
    if st == "BLOCKED":
        req(r.get("blocked_criterion") == "reference-intel-launch", "reference blocked criterion")
        req(r.get("attempted") is False, "blocked reference cannot claim an attempt")
        req(r.get("blocked_at") == "reference-hardware", "reference blocked_at")
        s(r.get("reason"), "reference.reason", 40)
        nc = r.get("not_claimed"); req(isinstance(nc, list) and len(nc) >= 4, "reference.not_claimed")
        rq = r.get("required_on_an_owner_controlled_intel_mac"); req(isinstance(rq, list) and len(rq) >= 5, "reference.required")
        return "BLOCKED", "no owner-controlled Intel Mac launch or project-open exists; phase cannot pass"
    req(st == "PASS", f"reference.status: {st!r}")
    hw = r.get("hardware"); req(isinstance(hw, dict), "reference.hardware")
    req(hw.get("owned_by_project") is True, "reference hardware ownership")
    s(hw.get("model"), "reference.hardware.model", 3); s(hw.get("board_id"), "reference.hardware.board_id", 6)
    s(hw.get("macos_build"), "reference.hardware.macos_build", 6); req(hw.get("uname_m") == "x86_64", "reference uname")
    ap = r.get("app"); req(isinstance(ap, dict), "reference.app")
    req(ap.get("sha256") == x["artifact_sha256"] and ap.get("main_executable_sha256") == x["main_executable_sha256"], "reference app hashes")
    req(ap.get("x86_64_cdhash_sha256") == x["main_x86_64_cdhash_sha256"] and ap.get("arm64_cdhash_sha256") == x["main_arm64_cdhash_sha256"], "reference cdhashes")
    la = r.get("launch"); req(isinstance(la, dict), "reference.launch")
    req(la.get("cold") is True and la.get("exit_code") == 0 and la.get("crash_free") is True, "reference launch result")
    h(la.get("log_sha256"), "reference.launch.log_sha256")
    pr = r.get("project"); req(isinstance(pr, dict), "reference.project")
    req(pr.get("opened") is True, "reference project open"); h(pr.get("sha256_before"), "project before"); h(pr.get("sha256_after"), "project after")
    req(pr.get("sha256_before") == pr.get("sha256_after"), "project bytes changed")
    af = r.get("hashes_after"); req(isinstance(af, dict), "reference.hashes_after")
    req(af.get("app_sha256") == x["artifact_sha256"] and af.get("main_executable_sha256") == x["main_executable_sha256"], "post-run hashes")
    op = r.get("operator"); req(isinstance(op, dict), "reference.operator")
    s(op.get("name"), "reference.operator.name", 2); s(op.get("timestamp"), "reference.operator.timestamp", 10)
    return "PASS", "owner-controlled Intel Mac cold launch and project-open are hash-bound and crash-free"

def check_arm(a, c):
    x = c["expected"]
    req(a.get("schema") == "darling.p005.arm-provisional.v1" and a.get("phase") == "P069", "arm schema")
    req(a.get("owner") == x["arm_owner"] and a.get("subject_phase") == "P005", "arm owner")
    req(a.get("status") == "provisional", "arm status")
    req(a.get("candidate") == x["excluded_candidate"], "arm candidate")
    req(a.get("binary_inspected") is False and a.get("reference_hardware_available") is False, "arm claims")
    req(a.get("verification_claimed") is False, "arm verification")
    req(isinstance(a.get("known_unknowns"), list) and len(a["known_unknowns"]) >= 5, "arm unknowns")
    req(isinstance(a.get("promotion_criteria"), list) and len(a["promotion_criteria"]) >= 4, "arm promotion")
    req(re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}", str(a.get("expires_on",""))) is not None, "arm expiry")
    s(a.get("must_not_block"), "arm.must_not_block", 30); scan(a)
    return "PASS", "ARM manifest is provisional, owned by P069, and claims no ARM verification"

def check_p004(c, root):
    gp = root / c["predecessor"]["contract_path"]; ap = root / c["predecessor"]["acceptance_path"]
    g, gb = read(gp, "P004 gates.json"); a, ab = read(ap, "P004 acceptance")
    req(sha(gb) == c["predecessor"]["contract_sha256"], "accepted P004 contract was modified")
    req(sha(ab) == c["predecessor"]["acceptance_sha256"], "accepted P004 acceptance was modified")
    req(g.get("phase") == "P004", "P004 phase")
    req(g.get("minimum_source_suite_counts") == {"baseline":174,"submodules":115,"build":224,"harness":110,"evidence":49}, "P004 suite floors changed")
    req(g.get("minimum_job_counts", {}).get("source") == 672, "P004 source total changed")
    req(g.get("required_faults") == ["wrong-result","crash","hang","missing-callback","missing-executable","fake-success"], "P004 fault matrix changed")
    req(g.get("required_jobs") == ["source","toolchain","build-a","build-b","independent-runtime"], "P004 required jobs changed")
    req(g.get("publication_proof_allowlist") == ["README.md","docs/compat/logic-pro/evidence/P004/*.json"], "P004 allowlist changed")
    req(a.get("schema") == "darling.p004.acceptance.v1" and a.get("phase") == "P004" and a.get("status") == "PASSED", "P004 acceptance")
    gr = a.get("gate_run"); req(isinstance(gr, dict), "P004 gate_run")
    req(gr.get("run_id") == c["predecessor"]["run_id"] and gr.get("run_attempt") == c["predecessor"]["run_attempt"], "P004 run identity")
    req(gr.get("head_sha") == c["predecessor"]["publication_commit"], "P004 publication SHA")
    req(gr.get("gate_job_id") == c["predecessor"]["gate_job_id"], "P004 gate job")
    req(gr.get("head_branch") == "main" and gr.get("event") == "push" and gr.get("conclusion") == "success", "P004 push-to-main run")
    arts = a.get("artifacts"); req(isinstance(arts, dict), "P004 artifacts")
    b = arts.get("gate_bundle"); req(isinstance(b, dict) and b.get("id") == c["predecessor"]["gate_artifact_id"], "P004 artifact id")
    req(b.get("expired") is False, "P004 artifact expired")
    r = a.get("gate_result"); req(isinstance(r, dict), "P004 gate_result")
    req(r.get("status") == "PASS" and r.get("phase_acceptance") == "READY FOR REVIEW" and r.get("all_criteria_verdict") == "PASS", "P004 gate result")
    req(r.get("failures") == [] and r.get("blockers") == [], "P004 failures/blockers")
    req(r.get("criteria") == ["artifact-inventory","required-stage-roles","hosted-producer-jobs","source-suite-floors","source-total-floor","frozen-fault-matrix","source-equivalence-a-to-b","exact-source-predecessors","gate-validator"], "P004 criteria changed")
    ms = a.get("official_job_measurements"); req(isinstance(ms, dict), "P004 measurements")
    for k, floor in g["minimum_source_suite_counts"].items():
        req(ms.get(k, 0) >= floor, f"P004 {k} below floor")
    req(ms.get("source_total", 0) >= 672, "P004 total below floor")
    rv = a.get("review_of_record"); req(isinstance(rv, dict), "P004 review")
    req(rv.get("kind") == "automated CI review" and rv.get("reviewer") == "github-actions[bot]", "P004 review identity")
    req(rv.get("independent_human_review") is False, "P004 human review claim")
    s(rv.get("disclosure"), "P004 review disclosure", 40)
    pp = root / "docs/compat/logic-pro/evidence/P004/predecessors.json"
    pv, _ = read(pp, "P004 predecessors")
    req(pv.get("tested_source_commit") == c["predecessor"]["tested_source_commit"], "P004 predecessor source")
    phases = pv.get("phases"); req(isinstance(phases, list) and len(phases) == 3, "P004 predecessor count")
    for row in phases:
        req(isinstance(row, dict) and row.get("status") == "PASS" and row.get("reviewer") == "github-actions[bot]", "P004 predecessor verdict")
        req(row.get("source_commit") == c["predecessor"]["tested_source_commit"], "P004 predecessor commit")
        ev = row.get("evidence"); req(isinstance(ev, dict), "P004 predecessor evidence")
        rel = ev.get("path"); req(isinstance(rel, str) and rel.startswith("publication/"), "P004 predecessor path")
        name = rel[len("publication/"):]; req(name and "/" not in name and name.endswith(".json"), "P004 predecessor basename")
        original = pp.parent / name; req(original.is_file() and not original.is_symlink(), "P004 original review missing")
        req(sha(original.read_bytes()) == ev.get("sha256") and original.stat().st_size == ev.get("size_bytes"), "P004 predecessor bytes changed")
    return "PASS", "P004 acceptance, 174/115/224/110/49 floors, 672 total, six-fault matrix, three reviews and automated-review caveat are unchanged"

def check_self(c, cb, expected_contract, checker, expected_checker):
    req(c.get("schema") == CONTRACT_SCHEMA and c.get("schema_version") == 1, "contract schema")
    req(c.get("phase") == "P005" and c.get("repository") == "shahroodazerov-stack/logic", "contract identity")
    s(c.get("description"), "contract.description", 60)
    req(c["predecessor"].get("required_status") == "PASSED" and c["predecessor"].get("required_gate_status") == "PASS", "contract predecessor")
    req(set(c["required_files"]) == set(REQUIRED_FILES), "contract required_files")
    req(set(c["expected"]) >= {"manifest_sha256","targets_sha256","target_selection_sha256","candidate_comparison_sha256","reference_launch_sha256","arm_provisional_sha256","artifact_sha256","artifact_size_bytes","apfs_partition_sha256","tree_sha256","bundle_id","version","build","minimum_os","mach_o_count","x86_64_count","arm64_count","arm64e_count","non_universal_count","mac_catalyst_slices","platform_slice_count","team_id","claim_scope","file_count","directory_count","symlink_count","total_file_bytes","bundle_info_count","main_executable_path","main_executable_sha256","main_x86_64_cdhash_sha256","main_arm64_cdhash_sha256","maximum_macos_x86_64_minimum_os","maximum_macos_arm64_minimum_os","receipt_size_bytes","selected_candidate","excluded_candidate","unverified_candidate","arm_owner","tool_sha256"}, "contract expected keys")
    req(set(c.get("allowed_platforms", [])) == {"macOS","macCatalyst"}, "contract platforms")
    rows = c.get("criteria"); req(isinstance(rows, list), "contract criteria")
    req([r.get("id") for r in rows] == CRITERIA, "criteria renumbered, reordered or removed")
    for r in rows:
        req(r.get("required") is True, f"criterion {r.get('id')} not required")
        s(r.get("description"), f"criterion {r.get('id')} description", 20)
    req(set(c.get("results", {})) == {"PASS","FAIL","BLOCKED"}, "contract results")
    actual = sha(cb); req(actual == expected_contract, "contract SHA-256 does not match the pinned workflow contract")
    ch = shafile(checker)
    if expected_checker is not None: req(ch == expected_checker, "checker SHA-256 does not match the pinned workflow hash")
    return "PASS", f"contract {actual} and checker {ch} are pinned; 8 required criteria are intact"

def check_recon(t, c, root):
    check_targets(t, c, root)
    return "PASS", "channel limitation, macOS 14.4 floor, universal slices and Apple-silicon-only features are reconciled"

def fatal(args, message):
    now = datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z")
    return {"schema":SCHEMA,"phase":"P005","generated_at":now,"repository":args.repository,
            "run_id":args.run_id,"run_attempt":args.run_attempt,"job":args.job,
            "tested_source_commit":args.commit,"publication_commit":args.publication or args.commit,
            "contract":{"path":str(args.contract),"sha256":None,"expected_sha256":args.expected_contract_sha256,"match":False},
            "criteria":[{"id":k,"required":True,"verdict":"FAIL","detail":message} for k in CRITERIA],
            "summary":{"passed":0,"failed":len(CRITERIA),"blocked":0,"total":len(CRITERIA),"status":"FAIL"},
            "phase_acceptance":"FAIL","failures":[message],"blockers":[],
            "limitations":["The contract could not be loaded; every criterion is fail-closed."]}

def build(args):
    root = args.root.resolve(); cp = (root / args.contract).resolve() if not args.contract.is_absolute() else args.contract
    try: c, cb = read(cp, "P005 contract")
    except E as exc: return fatal(args, str(exc)), 1
    files = {}; failures = []; blockers = []
    for key in REQUIRED_FILES:
        rel = c.get("required_files", {}).get(key)
        files[key] = (root / rel) if isinstance(rel, str) else None
    for key, path in files.items():
        eh = c.get("expected", {}).get(f"{key}_sha256")
        if path is None or not isinstance(eh, str): continue
        try:
            req(path.is_file() and not path.is_symlink(), f"{key}: missing regular file {path}")
            req(shafile(path) == eh, f"{key}: SHA-256 does not match the frozen contract")
        except E as exc: failures.append(str(exc))
    loaded = {}
    for key, path in files.items():
        if key == "target_selection" or path is None or not path.is_file(): continue
        try: loaded[key], _ = read(path, key)
        except E as exc: failures.append(str(exc))
    out = []
    def run(name, fn, *a):
        try:
            v, d = fn(*a); req(v in ("PASS","FAIL","BLOCKED"), "bad verdict"); out.append((name, v, str(d)))
        except E as exc: out.append((name, "FAIL", str(exc)))
        except Exception as exc: out.append((name, "FAIL", f"{type(exc).__name__}: {exc}"))
    run("macho-inventory", check_manifest, loaded.get("manifest"), c, root) if "manifest" in loaded else out.append(("macho-inventory","FAIL","manifest could not be loaded"))
    run("target-identity", check_targets, loaded.get("targets"), c, root) if "targets" in loaded else out.append(("target-identity","FAIL","targets could not be loaded"))
    run("newest-eligible", check_candidate, loaded.get("candidate_comparison"), c) if "candidate_comparison" in loaded else out.append(("newest-eligible","FAIL","candidate comparison could not be loaded"))
    run("reference-intel-launch", check_reference, loaded.get("reference_launch"), c) if "reference_launch" in loaded else out.append(("reference-intel-launch","FAIL","reference record could not be loaded"))
    run("channel-os-architecture-reconciliation", check_recon, loaded.get("targets"), c, root) if "targets" in loaded else out.append(("channel-os-architecture-reconciliation","FAIL","targets could not be loaded"))
    run("arm-provisional", check_arm, loaded.get("arm_provisional"), c) if "arm_provisional" in loaded else out.append(("arm-provisional","FAIL","ARM record could not be loaded"))
    run("p004-preserved", check_p004, c, root)
    run("gate-self-integrity", check_self, c, cb, args.expected_contract_sha256, Path(__file__).resolve(), args.expected_checker_sha256)
    by = {k:(v,d) for k,v,d in out}; rows = []
    for k in CRITERIA:
        v, d = by.get(k, ("FAIL","criterion did not run")); rows.append({"id":k,"required":True,"verdict":v,"detail":d})
        if v == "FAIL": failures.append(f"{k}: {d}")
        elif v == "BLOCKED": blockers.append(f"{k}: {d}")
    status = "FAIL" if failures else ("BLOCKED" if blockers else "PASS")
    x = c.get("expected", {}); now = datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace("+00:00","Z")
    report = {"schema":SCHEMA,"phase":"P005","generated_at":now,"repository":args.repository,
              "run_id":args.run_id,"run_attempt":args.run_attempt,"job":args.job,
              "tested_source_commit":args.commit,"publication_commit":args.publication or args.commit,
              "contract":{"path":str(args.contract),"sha256":sha(cb),"expected_sha256":args.expected_contract_sha256,
                          "match":sha(cb) == args.expected_contract_sha256},
              "target":{"id":x.get("selected_candidate"),"version":x.get("version"),"build":x.get("build"),
                        "bundle_id":x.get("bundle_id"),"minimum_os":x.get("minimum_os"),
                        "artifact_sha256":x.get("artifact_sha256"),"tree_sha256":x.get("tree_sha256")},
              "criteria":rows,
              "summary":{"passed":sum(r["verdict"]=="PASS" for r in rows),"failed":sum(r["verdict"]=="FAIL" for r in rows),
                         "blocked":sum(r["verdict"]=="BLOCKED" for r in rows),"total":len(rows),"status":status},
              "phase_acceptance":"READY FOR REVIEW" if status == "PASS" else status,
              "failures":failures,"blockers":blockers,
              "limitations":["The proprietary DMG is not committed; CI verifies metadata hashes and cannot re-walk every bundle byte.",
                             "No owner-controlled Intel Mac launch or project-open has been executed; P005 cannot pass until it exists.",
                             "The _MASReceipt is zero bytes; the gate records the owner's representation and does not verify a purchase chain.",
                             "The ARM manifest is provisional P069 research and makes no ARM execution claim.",
                             "P004 predecessor reviews are automated github-actions[bot] records, not an independent human sign-off."]}
    if args.require_official:
        try:
            req(os.environ.get("GITHUB_ACTIONS") == "true", "official mode requires GITHUB_ACTIONS=true")
            req(type(args.run_id) is int and args.run_id > 0, "official mode requires a positive run id")
            req(type(args.run_attempt) is int and args.run_attempt > 0, "official mode requires a positive run attempt")
            req(COMMIT.fullmatch(args.commit) is not None, "official mode requires an exact tested commit")
            req(COMMIT.fullmatch(args.publication or "") is not None, "official mode requires an exact publication commit")
            req(args.job not in ("", "local"), "official mode requires the real job name")
            req(args.expected_checker_sha256 is not None, "official mode requires a pinned checker hash")
        except E as exc:
            report["failures"].append(str(exc)); report["summary"]["status"] = "FAIL"; report["phase_acceptance"] = "FAIL"
    return report, {"PASS":0,"BLOCKED":3,"FAIL":1}[report["summary"]["status"]]

def markdown(r, path):
    lines = ["# P005 gate report","",f"- Phase: `P005`",f"- Repository: `{r['repository']}`",
             f"- Run: `{r['run_id']}` attempt `{r['run_attempt']}`, job `{r['job']}`",
             f"- Tested source: `{r['tested_source_commit']}`",f"- Publication: `{r['publication_commit']}`",
             f"- Contract SHA-256: `{r['contract']['sha256']}` (expected `{r['contract']['expected_sha256']}`)",
             f"- Overall: **{r['summary']['status']}**",f"- Phase acceptance: **{r['phase_acceptance']}**","",
             "## Per-criterion verdict","","| Criterion | Verdict | Detail |","|---|---|---|"]
    for row in r["criteria"]:
        lines.append(f"| `{row['id']}` | **{row['verdict']}** | {row['detail'].replace('|', chr(92) + '|').replace(chr(10), ' ')} |")
    lines += ["","## Failures",""] + ([f"- {x}" for x in r["failures"]] or ["- None."])
    lines += ["", "## Blockers", ""] + ([f"- {x}" for x in r["blockers"]] or ["- None."])
    lines += ["", "## Limitations", ""] + [f"- {x}" for x in r["limitations"]] + [""]
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines), encoding="utf-8")

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--root", type=Path, default=Path("."))
    ap.add_argument("--contract", type=Path, default=Path("docs/compat/logic-pro/gates-p005.json"))
    ap.add_argument("--expected-contract-sha256", required=True)
    ap.add_argument("--expected-checker-sha256", default=None)
    ap.add_argument("--repository", default="shahroodazerov-stack/logic")
    ap.add_argument("--commit", required=True)
    ap.add_argument("--publication", default=None)
    ap.add_argument("--run-id", type=int, default=0)
    ap.add_argument("--run-attempt", type=int, default=0)
    ap.add_argument("--job", default="local")
    ap.add_argument("--require-official", action="store_true")
    ap.add_argument("--output-json", required=True, type=Path)
    ap.add_argument("--output-markdown", required=True, type=Path)
    a = ap.parse_args(argv)
    r, code = build(a)
    a.output_json.parent.mkdir(parents=True, exist_ok=True)
    a.output_json.write_text(json.dumps(r, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    markdown(r, a.output_markdown)
    print(json.dumps({"phase":"P005","status":r["summary"]["status"],"phase_acceptance":r["phase_acceptance"],
                      "criteria":{x["id"]:x["verdict"] for x in r["criteria"]},
                      "failures":r["failures"],"blockers":r["blockers"]}, sort_keys=True))
    return code

if __name__ == "__main__":
    raise SystemExit(main())
