#!/usr/bin/env python3
"""closure.py against a small bundle whose every dependency edge is known.

    closure.py BUILD_DIR      (needs clang and the build's ld64)
"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[5]
build = Path(sys.argv[1])
failures = assertions = 0


def check(condition, message):
    global failures, assertions
    assertions += 1
    if not condition:
        failures += 1
        print("  " + message)


with tempfile.TemporaryDirectory() as scratch:
    work = Path(scratch)
    root, app = work / "root", work / "Test.app"

    def link(out: Path, source: str, *flags):
        out.parent.mkdir(parents=True, exist_ok=True)
        c = work / "source.c"
        c.write_text(source)
        subprocess.run(["clang-14", "-target", "x86_64-apple-macos11", "-nostdlib", "-w", str(c), "-o", str(out),
                        f"-fuse-ld={build}/src/external/cctools-port/cctools/ld64/src/x86_64-apple-darwin20-ld",
                        f"-Wl,-dylib_file,/usr/lib/libinner.dylib:{root}/usr/lib/libinner.dylib", *map(str, flags)], check=True, stdout=subprocess.DEVNULL)
        return out

    def dylib(name: str, source: str, *flags, at=None):
        return link(at or root / name.lstrip("/"), source, "-dynamiclib", f"-Wl,-install_name,{name}", *flags)

    inner = dylib("/usr/lib/libinner.dylib", 'int inner(void){return 1;} void binder(void)__asm__("dyld_stub_binder"); void binder(void){}')
    outer = dylib("/usr/lib/libouter.dylib", 'const char s[]="STUB: half called"; const char*half(void){return s;} int whole(void){return 1;}', f"-Wl,-reexport_library,{inner}")
    weak = dylib("/usr/lib/libweak.dylib", "int absent(void){return 1;}")
    gone = dylib("/usr/lib/libgone.dylib", "int lost(void){return 1;}")
    plug = dylib("@rpath/libplug.dylib", 'int whole(void); const char l[]="/usr/lib/liblate.dylib"; const char*plug(void){return whole()?l:0;}', outer, at=app / "Contents/Frameworks/libplug.dylib")
    link(app / "Contents/MacOS/Test", "int whole(void),inner(void),lost(void),plug(void),nowhere(void); extern int absent(void) __attribute__((weak_import)); const char*half(void);"
         "int main(void){return whole()+inner()+lost()+plug()+(absent?absent():0)+(half()!=0)+nowhere();}",
         outer, gone, plug, f"-Wl,-weak_library,{weak}", "-Wl,-rpath,@executable_path/../Frameworks", "-Wl,-U,_nowhere", "-Wl,-e,_main")
    link(app / "Contents/Helpers/tool", "int inner(void); int main(void){return inner();}", outer, "-Wl,-e,_main")
    (app / "Contents/Info.plist").write_text("not a Mach-O image")
    gone.unlink()
    weak.unlink()

    run = subprocess.run([sys.executable, ROOT / "tools/compat/logic-pro/closure.py", app, "--root", root, "--json", work / "out"], capture_output=True, text=True)
    print(run.stderr, end="")
    report = json.loads((work / "out").read_text())
    libraries = {l["name"]: (l["status"], l["kinds"]) for l in report["libraries"]}
    symbols = {s["name"]: (s["status"], s["weak"]) for s in report["symbols"]}
    check(run.returncode == 1, "missing requirements give exit status 1")
    check(report["images"] == 3, f"the program, its library and its helper: {report['images']}")
    check(libraries == {"/usr/lib/libinner.dylib": ("ok", ["required"]), "/usr/lib/libouter.dylib": ("ok", ["required"]), "/usr/lib/libgone.dylib": ("missing", ["required"]),
                        "/usr/lib/libweak.dylib": ("missing", ["weak"]), "@rpath/libplug.dylib": ("ok", ["required"])}, f"libraries: {libraries}")
    check(symbols == {"_half": ("stub", False), "_lost": ("missing", False), "_absent": ("missing", True), "_nowhere": ("missing", False)}, f"symbols: {symbols}")
    check([l["name"] for l in report["unresolved_late_loads"]] == ["/usr/lib/liblate.dylib"], "late load found in strings")
    helper = subprocess.run([sys.executable, ROOT / "tools/compat/logic-pro/closure.py", app / "Contents/Helpers/tool", "--root", root], capture_output=True, text=True)
    check(helper.returncode == 0, "a program whose reexported symbol resolves is complete: " + helper.stdout)

print(f"{'FAIL' if failures else 'PASS'} known_bundle ({assertions} assertions)")
print(f"RESULT {'FAIL' if failures else 'PASS'} assertions={assertions} failures={failures}")
sys.exit(failures != 0)
