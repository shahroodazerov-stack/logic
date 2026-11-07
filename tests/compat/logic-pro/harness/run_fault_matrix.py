#!/usr/bin/env python3
"""P004 live fault-injection runner.

A successful Python process is not proof that a computation or callback worked.
This runner executes an actual subprocess for each fault, validates independently
observable results, and retains original stdout/stderr/exit/deadline evidence.
It never treats the expected failure of a fault fixture as compatibility PASS.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile
import time

EXPECTED_VALUE = 42
EXPECTED_CALLBACKS = ["initialized", "rendered", "completed"]
EXPECTED_EFFECT = b"p004-rendered-value=42\n"
FAULT_EXPECTATIONS = {
    "wrong-result": "wrong-result",
    "crash": "process-crash",
    "hang": "deadline-exceeded",
    "missing-callback": "missing-callback",
    "missing-executable": "missing-executable",
    "fake-success": "no-observable-side-effect",
}

# Windows reports an unhandled fast-fail as a positive NTSTATUS DWORD, unlike
# POSIX where a signal is a negative return code. os.abort() uses __fastfail,
# which surfaces as STATUS_STACK_BUFFER_OVERRUN (0xC0000409).
WINDOWS_ABORT_STATUS = 0xC0000409


def is_crash_status(return_code: int | None) -> bool:
    """Return true only for an abnormal termination, not an ordinary exit.

    POSIX supplies the signal as a negative code. Windows supplies an
    unsigned NTSTATUS; only the exact abort fast-fail code is accepted here,
    so a normal exit or an unrelated nonzero status is never called a crash.
    """
    if return_code is None:
        return False
    if return_code < 0:
        return True
    return os.name == "nt" and (return_code & 0xFFFFFFFF) == WINDOWS_ABORT_STATUS

# Each probe runs in a fresh subprocess and private temporary directory.
# The crash fixture disables core dumps in its child before aborting.
PROBE_SOURCE = r"""
import json
import os
import time

try:
    import resource
except ImportError:
    resource = None

fault = os.environ["P004_FAULT"]
if fault == "crash":
    if resource is not None:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    os.abort()
if fault == "hang":
    time.sleep(30)

value = 41 if fault == "wrong-result" else 42
callbacks = [] if fault == "missing-callback" else ["initialized", "rendered", "completed"]
if fault != "fake-success":
    with open(os.environ["P004_EFFECT"], "wb") as stream:
        stream.write(b"p004-rendered-value=42\n")
print(json.dumps({
    "nonce": os.environ["P004_NONCE"],
    "value": value,
    "callbacks": callbacks,
}, sort_keys=True), flush=True)
"""


def digest(raw: bytes) -> str:
    return hashlib.sha256(raw).hexdigest()


def run_case(case: str, *, timeout_seconds: float = 1.5) -> dict:
    """Run an independently checked positive control or one of six faults.

    Return the observed failure reason, not a guessed label.  A fault fixture
    counts as detected only if the reason matches the declared fault contract.
    """
    if case != "control" and case not in FAULT_EXPECTATIONS:
        raise ValueError("unknown fault case: " + case)
    if not 0.1 <= timeout_seconds <= 10:
        raise ValueError("test deadline must be bounded between 0.1 and 10 seconds")

    nonce = secrets.token_hex(16)
    with tempfile.TemporaryDirectory(prefix="p004-fault-") as directory:
        effect = Path(directory) / "observable-result.bin"
        command = (
            [str(Path(directory) / "executable-that-must-not-exist")]
            if case == "missing-executable"
            else [sys.executable, "-B", "-c", PROBE_SOURCE]
        )
        env = os.environ.copy()
        env.update({
            "P004_FAULT": case,
            "P004_EFFECT": str(effect),
            "P004_NONCE": nonce,
            "PYTHONDONTWRITEBYTECODE": "1",
        })
        started = time.monotonic()
        error = None
        timed_out = False
        return_code = None
        stdout = ""
        stderr = ""
        try:
            process = subprocess.run(
                command,
                cwd=directory,
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                timeout=timeout_seconds,
                check=False,
            )
        except FileNotFoundError as exc:
            error = "missing-executable"
            stderr = str(exc)
        except subprocess.TimeoutExpired as exc:
            timed_out = True
            error = "deadline-exceeded"
            stdout = (exc.stdout or b"").decode("utf-8", "replace") if isinstance(exc.stdout, bytes) else (exc.stdout or "")
            stderr = (exc.stderr or b"").decode("utf-8", "replace") if isinstance(exc.stderr, bytes) else (exc.stderr or "")
        else:
            stdout, stderr, return_code = process.stdout, process.stderr, process.returncode
            if is_crash_status(return_code):
                error = "process-crash"
            elif return_code != 0:
                error = "nonzero-exit"
            else:
                lines = stdout.splitlines()
                if len(lines) != 1:
                    error = "missing-or-extra-result"
                else:
                    try:
                        payload = json.loads(lines[0])
                    except (json.JSONDecodeError, TypeError):
                        error = "malformed-result"
                    else:
                        if not isinstance(payload, dict) or payload.get("nonce") != nonce:
                            error = "nonce-mismatch"
                        elif type(payload.get("value")) is not int or payload["value"] != EXPECTED_VALUE:
                            error = "wrong-result"
                        elif payload.get("callbacks") != EXPECTED_CALLBACKS:
                            error = "missing-callback"
                        elif not effect.is_file() or effect.read_bytes() != EXPECTED_EFFECT:
                            error = "no-observable-side-effect"

        elapsed_ms = round((time.monotonic() - started) * 1000, 3)
        expected = FAULT_EXPECTATIONS.get(case)
        detected = error == expected if expected is not None else error is None
        observed_effect = effect.read_bytes() if effect.is_file() else b""
        return {
            "case": case,
            "expected_detection": expected,
            "observed_detection": error,
            "detected": detected,
            "oracle_rejected": error is not None,
            "observed_process_exit_code": return_code,
            "timed_out": timed_out,
            "timeout_seconds": timeout_seconds,
            "elapsed_ms": elapsed_ms,
            "stdout": stdout,
            "stderr": stderr,
            "stdout_sha256": digest(stdout.encode("utf-8", "replace")),
            "stderr_sha256": digest(stderr.encode("utf-8", "replace")),
            "effect_size_bytes": len(observed_effect),
            "effect_sha256": digest(observed_effect),
            "effect_hex": observed_effect.hex(),
            "nonce": nonce,
            "nonce_sha256": digest(nonce.encode()),
        }


def save_json(path: Path, record: dict) -> tuple[int, str]:
    raw = (json.dumps(record, sort_keys=True, indent=2, ensure_ascii=True) + "\n").encode("utf-8")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(raw)
    return len(raw), digest(raw)


def publish_new_report(destination: Path, raw: bytes) -> None:
    """Create a brand-new evidence file; never reuse or overwrite old bytes."""
    destination.parent.mkdir(parents=True, exist_ok=True)
    try:
        descriptor = os.open(destination, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644)
    except FileExistsError as exc:
        raise ValueError(
            "refusing to overwrite existing detector evidence: " + str(destination)
        ) from exc
    with os.fdopen(descriptor, "wb") as stream:
        stream.write(raw)


def encode_report(report: dict) -> bytes:
    return (json.dumps(report, sort_keys=True, indent=2, ensure_ascii=True) + "\n").encode("utf-8")


def run_detector(case: str, destination: Path, *, timeout_seconds: float) -> tuple[int, dict]:
    """Execute the real detector CLI and return its OS-observed exit status.

    The detector writes its observation before exiting. A Python exception,
    nonzero status without a report, or deadline overrun cannot be promoted to
    an expected detection just because the outer process was unsuccessful.
    The detector writes into a fresh private directory; only bytes produced by
    this invocation can be published, so an old green report cannot be reused.
    """
    if case != "control" and case not in FAULT_EXPECTATIONS:
        raise ValueError("unknown fault case: " + case)
    if not 0.1 <= timeout_seconds <= 10:
        raise ValueError("test deadline must be bounded between 0.1 and 10 seconds")
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.exists() or destination.is_symlink():
        raise ValueError(
            "refusing to overwrite existing detector evidence: " + str(destination)
        )
    with tempfile.TemporaryDirectory(prefix="p004-detector-", dir=str(destination.parent)) as directory:
        produced = (Path(directory) / "report.json").resolve()
        command = [
            sys.executable, "-B", str(Path(__file__).resolve()),
            "--case", case, "--output", str(produced),
            "--timeout-seconds", str(timeout_seconds),
        ]
        try:
            detector = subprocess.run(
                command, check=False, stdout=subprocess.PIPE,
                stderr=subprocess.PIPE, text=True,
                timeout=timeout_seconds + 5.0,
            )
        except subprocess.TimeoutExpired as exc:
            report = {
                "case": case, "detected": False,
                "observed_detection": "detector-timeout",
                "detector_cli_stdout": str(exc.stdout or ""),
                "detector_cli_stderr": str(exc.stderr or ""),
            }
            publish_new_report(destination, encode_report(report))
            return 124, report
        if not produced.is_file() or produced.is_symlink():
            report = {
                "case": case, "detected": False,
                "observed_detection": "detector-produced-no-report",
                "detector_cli_stdout": detector.stdout,
                "detector_cli_stderr": detector.stderr,
            }
            publish_new_report(destination, encode_report(report))
            return detector.returncode, report
        raw = produced.read_bytes()
        try:
            report = json.loads(raw)
        except (json.JSONDecodeError, UnicodeError):
            report = None
        if not isinstance(report, dict) or report.get("case") != case:
            report = {
                "case": case, "detected": False,
                "observed_detection": "detector-produced-invalid-report",
                "detector_cli_stdout": detector.stdout,
                "detector_cli_stderr": detector.stderr,
            }
            publish_new_report(destination, encode_report(report))
            return detector.returncode, report
        publish_new_report(destination, raw)
        return detector.returncode, report


def run_matrix(output: Path, *, timeout_seconds: float = 1.5, artifact_prefix: str = "") -> dict:
    """Write independent live detector process exits and hashed observations."""
    if artifact_prefix and (
        not artifact_prefix.startswith("p004-source-")
        or len(artifact_prefix) != len("p004-source-") + 40
        or any(ch not in "0123456789abcdef" for ch in artifact_prefix[-40:])
    ):
        raise ValueError("artifact prefix must bind the exact source SHA")
    path_prefix = artifact_prefix + "/" if artifact_prefix else ""
    output.mkdir(parents=True, exist_ok=True)
    control_path = output / "faults/control.json"
    control_exit, control = run_detector(
        "control", control_path, timeout_seconds=timeout_seconds
    )
    control_raw = control_path.read_bytes()
    control_size, control_hash = len(control_raw), digest(control_raw)
    faults = []
    for case, expected in FAULT_EXPECTATIONS.items():
        path = "faults/" + case + ".json"
        artifact_path = output / path
        detector_exit, result = run_detector(
            case, artifact_path, timeout_seconds=timeout_seconds
        )
        raw = artifact_path.read_bytes()
        faults.append({
            "id": case,
            "status": (
                "DETECTED" if detector_exit == 1
                and result.get("detected") is True
                and result.get("observed_detection") == expected
                and result.get("oracle_rejected") is True
                else "UNDETECTED"
            ),
            "expected_reason": expected,
            "observed_reason": result.get("observed_detection"),
            "detector_exit_code": detector_exit,
            "artifact": {
                "path": path_prefix + path,
                "sha256": digest(raw),
                "size_bytes": len(raw),
            },
        })
    success = (
        control_exit == 0
        and control.get("detected") is True
        and control.get("oracle_rejected") is False
        and all(item["status"] == "DETECTED" for item in faults)
    )
    summary = {
        "schema_version": 1,
        "status": "PASS" if success else "FAIL",
        "control": {
            "status": "PASS" if control_exit == 0 and control.get("detected") else "FAIL",
            "detector_exit_code": control_exit,
            "artifact": {
                "path": path_prefix + "faults/control.json",
                "sha256": control_hash,
                "size_bytes": control_size,
            },
        },
        "fault_matrix": faults,
    }
    save_json(output / "fault-matrix.json", summary)
    return summary


def main() -> int:
    parser = argparse.ArgumentParser(description="Run P004 fault-injection compatibility probes")
    parser.add_argument("--output", type=Path, required=True, help="Evidence directory or --case output JSON")
    parser.add_argument("--case", choices=("control", *FAULT_EXPECTATIONS))
    parser.add_argument("--timeout-seconds", type=float, default=1.5)
    parser.add_argument("--artifact-prefix", default="", help="p004-source-<commit> stage root for published paths")
    args = parser.parse_args()
    if args.case is not None:
        result = run_case(args.case, timeout_seconds=args.timeout_seconds)
        save_json(args.output, result)
        print(json.dumps({
            "case": args.case,
            "oracle_rejected": result["oracle_rejected"],
            "observed_detection": result["observed_detection"],
        }, sort_keys=True))
        # This is an actual process exit, not a fabricated manifest value.
        return 1 if result["oracle_rejected"] else 0

    summary = run_matrix(args.output, timeout_seconds=args.timeout_seconds, artifact_prefix=args.artifact_prefix)
    print(json.dumps({
        "status": summary["status"],
        "detected": sum(x["status"] == "DETECTED" for x in summary["fault_matrix"]),
        "required": len(FAULT_EXPECTATIONS),
        "control": summary["control"]["status"],
    }, sort_keys=True))
    return 0 if summary["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
