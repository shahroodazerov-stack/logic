#!/usr/bin/env python3
"""Run the Linux-only roadmap gates inside an installed Darling.

Everything here runs on one Linux machine: no Mac, no Logic Pro, no other Apple
binary. Audio goes to a private PulseAudio server whose output is looped back
to its input. A phase's status is derived from which guest test cases passed;
it is never written by hand, and a pass says nothing about Logic Pro itself.

    linux_gates.py --build-dir BUILD --out results.json [--only hal,vdsp]

Configure the build with -DDARLING_GUEST_TESTS=ON and install it first.
Exit status: 0 if every test that ran passed, 1 if not.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[3]
MANIFEST = ROOT / "docs/compat/logic-pro/linux-gates.json"
SOURCES = ROOT / "tests/compat/logic-pro/guest-gates/src"
HOST_TESTS = ROOT / "tests/compat/logic-pro/guest-gates/host"  # name.py BUILD_DIR, same output protocol
README = ROOT / "README.md"
BEGIN, END = "<!-- linux-gates:begin -->", "<!-- linux-gates:end -->"
RESULT = re.compile(r"^RESULT (PASS|FAIL) assertions=(\d+) failures=(\d+)$", re.M)
CASE = re.compile(r"^(PASS|FAIL) (\w+) \((\d+) assertions\)$", re.M)


def parse(output: str, returncode: int) -> dict:
    """A test passes only with one RESULT PASS, no failed case, and exit 0."""
    results = RESULT.findall(output)
    cases = {name: verdict for verdict, name, _ in CASE.findall(output)}
    ok = (returncode == 0 and len(results) == 1 and results[0][0] == "PASS" and results[0][2] == "0"
          and int(results[0][1]) > 0 and bool(cases) and "FAIL" not in cases.values())
    return {"status": "PASS" if ok else "FAIL", "returncode": returncode, "cases": cases,
            "assertions": int(results[0][1]) if len(results) == 1 else 0}


def phase_status(phase: dict, tests: dict) -> str:
    """Requirements are "test" or "test:case"; anything uncovered blocks PASS."""
    def passed(requirement: str) -> bool:
        name, _, case = requirement.partition(":")
        result = tests.get(name, {})
        return result.get("cases", {}).get(case) == "PASS" if case else result.get("status") == "PASS"

    wanted = phase.get("requires", [])
    met = [passed(r) for r in wanted]
    if wanted and all(met) and not phase.get("missing"):
        return "PASS"
    return "PARTIAL" if any(met) else "FAIL" if wanted else "NOT STARTED"


def write_readme(results: dict, manifest: dict) -> None:
    """Regenerate the README's Linux gate table from a complete run."""
    text = README.read_text()
    titles = re.findall(r"^\| \[(P\d{3})\]\(#p\d{3}\) \| ([^|]+) \|", text, re.M)
    rows = ["| Phase | Linux gate | Verified by | Still missing on Linux |", "| --- | --- | --- | --- |"]
    counts: dict = {}
    for name, title in titles:
        phase = manifest["phases"].get(name, {})
        status = results["phases"].get(name, "NOT STARTED")
        counts[status] = counts.get(status, 0) + 1
        clean = lambda items: "; ".join(items).replace("|", "/") or "—"
        rows.append(f"| [{name}](#{name.lower()}) {title.strip()} | **{status}** | {clean(phase.get('requires', []))} | {clean(phase.get('missing', []))} |")
    summary = ", ".join(f"{count} {status}" for status, count in sorted(counts.items()))
    passed = sum(t["status"] == "PASS" for t in results["tests"].values())
    block = f"{BEGIN}\n{summary}. {passed} of {len(results['tests'])} test programs pass at `{results['source'][:12]}`.\n\n" + "\n".join(rows) + f"\n{END}"
    README.write_text(re.sub(re.escape(BEGIN) + ".*?" + re.escape(END), lambda _: block, text, count=1, flags=re.S))


class Pulse:
    """Null sink "loop"; its monitor is the source "loopin"."""

    def __init__(self, directory: Path):
        self.socket = directory / "sock"
        for name in ("rt", "st"):
            (directory / name).mkdir(mode=0o700)
        self.env = {"PATH": os.environ["PATH"], "HOME": str(directory), "XDG_RUNTIME_DIR": str(directory),
                    "PULSE_RUNTIME_PATH": str(directory / "rt"), "PULSE_STATE_PATH": str(directory / "st"),
                    "PULSE_SERVER": f"unix:{self.socket}"}
        self.processes = [subprocess.Popen(
            ["pulseaudio", "-n", "--exit-idle-time=-1", "--daemonize=no", "--log-target=stderr",
             "-L", f"module-native-protocol-unix auth-anonymous=1 socket={self.socket}",
             "-L", "module-null-sink sink_name=loop format=float32le rate=48000 channels=2"],
            env=self.env, stdout=subprocess.DEVNULL, stderr=(directory / "log").open("wb"))]
        deadline = time.monotonic() + 15
        while subprocess.run(["pactl", "info"], env=self.env, capture_output=True).returncode:
            if time.monotonic() > deadline:
                raise RuntimeError("PulseAudio did not start")
            time.sleep(0.1)
        # Best effort: small buffers need a server the kernel runs on time.
        subprocess.run(["chrt", "-f", "-a", "-p", "40", str(self.processes[0].pid)], capture_output=True)
        self.source = self.load()
        # An idle null sink renders two seconds at a time. A quiet client keeps
        # it on the short period that hardware would have.
        self.processes.append(subprocess.Popen(
            ["pacat", "--playback", "-d", "loop", "--latency-msec=4", "--format=float32le", "--rate=48000",
             "--channels=2"], env=self.env, stdin=open("/dev/zero", "rb"), stderr=subprocess.DEVNULL))
        time.sleep(1)

    def pactl(self, *args: str) -> str:
        return subprocess.run(["pactl", *args], env=self.env, check=True, capture_output=True, text=True).stdout.strip()

    def load(self) -> str:
        return self.pactl("load-module", "module-remap-source", "source_name=loopin", "master=loop.monitor", "remix=no")

    def react(self, line: str) -> None:
        if line == "HOTPLUG remove":
            self.pactl("unload-module", self.source)
        elif line == "HOTPLUG add":
            self.source = self.load()

    def close(self) -> None:
        for process in reversed(self.processes):
            process.terminate()
            process.wait(10)


class Darling:
    def __init__(self, executable: str, prefix: Path, extra: dict):
        self.executable = executable
        self.env = {"PATH": "/usr/bin:/bin", "HOME": str(prefix.parent), "DPREFIX": str(prefix), **extra}
        for _ in range(3):  # the first start also creates the prefix
            boot = subprocess.run([executable, "shell", "/bin/echo", "ready"], env=self.env, capture_output=True, text=True, timeout=300)
            if boot.returncode == 0 and "ready" in boot.stdout:
                return
            time.sleep(1)
        raise RuntimeError(f"Darling did not start: {boot.stderr[-500:]}")

    def run(self, program: Path, args: list, timeout: float, react=lambda line: None) -> tuple:
        process = subprocess.Popen([self.executable, "exec", str(program), *args], env=self.env, text=True, errors="replace",
                                   stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
        expired = threading.Event()

        def kill() -> None:
            expired.set()
            os.killpg(process.pid, signal.SIGKILL)
        timer = threading.Timer(timeout, kill)
        timer.start()
        lines = []
        for line in process.stdout:
            lines.append(line)
            react(line.strip())
        code = process.wait()
        timer.cancel()
        return "".join(lines) + ("TIMEOUT\n" if expired.is_set() else ""), 124 if expired.is_set() else code

    def close(self) -> None:
        subprocess.run([self.executable, "shutdown"], env=self.env, capture_output=True, timeout=60)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--darling", default="/opt/darling/bin/darling")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--only", help="comma-separated test names")
    parser.add_argument("--readme", action="store_true", help="also rewrite the README's Linux gate table")
    args = parser.parse_args()
    if args.readme and args.only:
        parser.error("--readme needs a complete run")
    manifest = json.loads(MANIFEST.read_text())
    known = sorted(p.stem for p in SOURCES.glob("*.*") if "LINK:" in p.read_text(errors="replace").split("\n", 1)[0]) + sorted(p.stem for p in HOST_TESTS.glob("*.py"))
    names = args.only.split(",") if args.only else known
    unknown = set(names) - set(known)
    if unknown:
        parser.error(f"unknown tests: {', '.join(sorted(unknown))}")

    tests = {}
    work = Path(tempfile.mkdtemp(prefix="linux-gates-"))
    pulse = darling = None
    try:
        pulse = Pulse(work)
        darling = Darling(args.darling, work / "prefix", {"PULSE_SERVER": pulse.env["PULSE_SERVER"]})
        for name in names:
            spec = manifest["tests"].get(name, {})
            program = args.build_dir.resolve() / "guest-tests" / name
            host = HOST_TESTS / f"{name}.py"
            if host.is_file():
                run = subprocess.run([sys.executable, str(host), str(args.build_dir.resolve()), *spec.get("args", [])], stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT, text=True, errors="replace", timeout=spec.get("timeout", 120))
                tests[name] = parse(run.stdout, run.returncode)
                if tests[name]["status"] != "PASS":
                    print(run.stdout[-4000:])
            elif not program.is_file():
                tests[name] = {"status": "FAIL", "returncode": None, "cases": {}, "assertions": 0, "error": "not built"}
            else:
                output, code = darling.run(program, spec.get("args", []), spec.get("timeout", 120), pulse.react)
                tests[name] = parse(output, code)
                if tests[name]["status"] != "PASS":
                    print(output[-4000:])
            print(f"{tests[name]['status']} {name} ({tests[name]['assertions']} assertions)", flush=True)
    finally:
        if darling:
            darling.close()
        if pulse:
            pulse.close()
        shutil.rmtree(work, ignore_errors=True)

    phases = {name: phase_status(phase, tests) for name, phase in manifest["phases"].items()}
    if not args.only:
        for name, status in phases.items():
            print(f"{name} {status}")
    if args.out or args.readme:
        head = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        dirty = bool(subprocess.run(["git", "-C", str(ROOT), "status", "--porcelain", "-uno"], capture_output=True, text=True).stdout)
        results = {"source": head, "modified": dirty, "tests": tests, "phases": phases}
        if args.out:
            args.out.write_text(json.dumps(results, indent=1) + "\n")
        if args.readme:
            write_readme(results, manifest)
    return 0 if all(t["status"] == "PASS" for t in tests.values()) else 1


if __name__ == "__main__":
    sys.exit(main())
