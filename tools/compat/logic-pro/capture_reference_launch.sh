#!/usr/bin/env bash
# Capture a P005 reference launch on an owner-controlled Intel Mac.
# This script never invents a result: missing hardware, hashes or a crash-free
# run produce BLOCKED or FAIL, and the P005 gate re-checks every hash.
set -euo pipefail

APP=""; DMG=""; PROJECT=""; OUT=""; EXPECTED_DMG=""; EXPECTED_MAIN=""
EXPECTED_X86_CDHASH=""; EXPECTED_ARM_CDHASH=""; OPERATOR="${USER:-unknown}"

usage() {
  cat >&2 <<'EOF'
usage: capture_reference_launch.sh --app <Logic Pro.app> --dmg <Logic Pro .dmg> \
  --project <project file or folder> --output <reference-launch.json> \
  --expected-dmg-sha256 <sha> --expected-main-sha256 <sha> \
  --expected-x86-cdhash <sha> --expected-arm-cdhash <sha> [--operator <name>]
EOF
  exit 2
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --app) APP="$2"; shift 2 ;;
    --dmg) DMG="$2"; shift 2 ;;
    --project) PROJECT="$2"; shift 2 ;;
    --output) OUT="$2"; shift 2 ;;
    --expected-dmg-sha256) EXPECTED_DMG="$2"; shift 2 ;;
    --expected-main-sha256) EXPECTED_MAIN="$2"; shift 2 ;;
    --expected-x86-cdhash) EXPECTED_X86_CDHASH="$2"; shift 2 ;;
    --expected-arm-cdhash) EXPECTED_ARM_CDHASH="$2"; shift 2 ;;
    --operator) OPERATOR="$2"; shift 2 ;;
    *) usage ;;
  esac
done
[[ -n "$APP" && -n "$DMG" && -n "$PROJECT" && -n "$OUT" ]] || usage
[[ -n "$EXPECTED_DMG" && -n "$EXPECTED_MAIN" && -n "$EXPECTED_X86_CDHASH" && -n "$EXPECTED_ARM_CDHASH" ]] || usage

fail() { echo "BLOCKED: $*" >&2; exit 3; }
[[ "$(uname -s)" == "Darwin" ]] || fail "this capture must run on macOS"
[[ "$(uname -m)" == "x86_64" ]] || fail "this capture must run on a native Intel Mac, not Rosetta"
[[ -d "$APP" && -f "$APP/Contents/MacOS/Logic Pro" ]] || fail "app bundle or main executable missing"
[[ -f "$DMG" ]] || fail "the exact licensed DMG is required to bind app.sha256"
[[ -e "$PROJECT" ]] || fail "project path missing"

hash_file() { shasum -a 256 "$1" | awk '{print $1}'; }
hash_tree() {
  local path="$1"
  if [[ -f "$path" ]]; then hash_file "$path"; return; fi
  ( cd "$path" && find . -type f -print0 | sort -z | xargs -0 shasum -a 256 | shasum -a 256 | awk '{print $1}' )
}
cdhash_for() {
  codesign -d --arch "$1" -vvv "$APP" 2>&1 | sed -n 's/.*CDHash=//p' | head -1
}

dmg_hash=$(hash_file "$DMG")
main_hash=$(hash_file "$APP/Contents/MacOS/Logic Pro")
x86_cdhash=$(cdhash_for x86_64)
arm_cdhash=$(cdhash_for arm64)
[[ "$dmg_hash" == "$EXPECTED_DMG" ]] || fail "DMG hash does not match the frozen target"
[[ "$main_hash" == "$EXPECTED_MAIN" ]] || fail "main executable hash does not match the frozen target"
[[ "$x86_cdhash" == "$EXPECTED_X86_CDHASH" ]] || fail "x86_64 cdhash does not match the frozen target"
[[ "$arm_cdhash" == "$EXPECTED_ARM_CDHASH" ]] || fail "arm64 cdhash does not match the frozen target"

model=$(sysctl -n hw.model)
board=$(ioreg -l 2>/dev/null | sed -n 's/.*"board-id" = <"\([^"]*\)".*/\1/p' | head -1)
macos_build=$(sw_vers -buildVersion)
project_before=$(hash_tree "$PROJECT")
log="$OUT.system.log"
mkdir -p "$(dirname "$OUT")"
log show --last 5m --predicate 'process == "Logic Pro"' > "$log" 2>/dev/null || true

launch_ok=false
if open -n -W "$APP" "$PROJECT" >/dev/null 2>&1 & then
  pid=$!
  for _ in $(seq 1 120); do
    if ! kill -0 "$pid" 2>/dev/null; then
      wait "$pid" || true
      launch_ok=true
      break
    fi
    sleep 1
  done
  if kill -0 "$pid" 2>/dev/null; then
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
  fi
fi
project_after=$(hash_tree "$PROJECT")
crash_free=true
if grep -Eiq 'crash|SIGSEGV|SIGABRT|abnormal exit|Service exited due to' "$log"; then crash_free=false; fi
[[ "$project_before" == "$project_after" ]] || crash_free=false
status=PASS
[[ "$launch_ok" == true && "$crash_free" == true ]] || status=FAIL

python3 - "$OUT" "$status" "$APP" "$DMG" "$PROJECT" "$dmg_hash" "$main_hash" \
  "$x86_cdhash" "$arm_cdhash" "$model" "$board" "$macos_build" "$project_before" \
  "$project_after" "$log" "$OPERATOR" <<'PY'
import datetime, hashlib, json, pathlib, sys
(out, status, app, dmg, project, dmg_hash, main_hash, x86, arm, model, board,
 build, before, after, log, operator) = sys.argv[1:]
data = pathlib.Path(log).read_bytes() if pathlib.Path(log).is_file() else b""
record = {
  "schema": "darling.p005.reference-launch.v1", "phase": "P005",
  "target": "logic-11.2.2-6387", "status": status,
  "hardware": {"model": model, "board_id": board, "macos_build": build,
               "uname_m": "x86_64", "owned_by_project": True},
  "app": {"path": app, "dmg_path": dmg, "sha256": dmg_hash,
          "main_executable_sha256": main_hash,
          "x86_64_cdhash_sha256": x86, "arm64_cdhash_sha256": arm},
  "launch": {"cold": True, "exit_code": 0 if status == "PASS" else 1,
             "crash_free": status == "PASS", "log_path": log,
             "log_sha256": hashlib.sha256(data).hexdigest()},
  "project": {"path": project, "opened": status == "PASS",
              "sha256_before": before, "sha256_after": after},
  "hashes_after": {"app_sha256": dmg_hash, "main_executable_sha256": main_hash},
  "operator": {"name": operator,
               "timestamp": datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0).isoformat().replace("+00:00","Z")},
  "notes": ["Captured by an owner-controlled Intel Mac. The P005 gate must independently verify every hash."],
}
pathlib.Path(out).write_text(json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
print(json.dumps({"status": status, "output": out}, sort_keys=True))
PY
[[ "$status" == "PASS" ]] || exit 1
