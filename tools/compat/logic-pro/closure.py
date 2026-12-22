#!/usr/bin/env python3
"""Static dependency closure of a macOS application against a Darling install.

    closure.py APP_OR_DIRECTORY --root /opt/darling/libexec/darling [--json out.json]

Every x86_64 Mach-O image in the bundle is read, its libraries are resolved the
way dyld resolves them, and each imported symbol is classified:

    ok       exported by the library it is bound to
    stub     exported, but Darling's implementation only reports "STUB: ... called"
    missing  not exported anywhere it could bind
Libraries the images name only in strings are listed as possible late loads.
The result is what a run could need, not a statement that a run succeeds. Only
names are reported; nothing is copied out of the application. Exit status: 1
if a required library or symbol is missing, else 0.
"""
from __future__ import annotations

import argparse
from collections import defaultdict
from functools import lru_cache
import json
from pathlib import Path
import re
import struct
import sys

CPU_X86_64 = 0x01000007
FAT = {0xCAFEBABE: ">5I", 0xCAFEBABF: ">2I2Q2I"}
KINDS = {0x0C: "required", 0x80000018: "weak", 0x8000001F: "reexport", 0x20: "lazy", 0x80000023: "upward"}
ID_DYLIB, SYMTAB, RPATH = 0x0D, 0x02, 0x8000001C
DYLD_INFO, DYLD_INFO_ONLY, EXPORTS_TRIE = 0x22, 0x80000022, 0x80000033
MACHO_MAGIC = b"\xcf\xfa\xed\xfe"
STUB = re.compile(rb"STUB: ([\w$]+)")
LATE = re.compile(rb"(?:@rpath|@executable_path|@loader_path|/System/Library|/usr/lib|/Library)/[\w ./+-]+(?:\.dylib|\.framework/[\w./+-]+|\.bundle/[\w./+-]+)")


class Image:
    def __init__(self, path: Path):
        self.path = path
        data = path.read_bytes()
        magic = struct.unpack_from(">I", data)[0] if len(data) >= 8 else 0
        self.slices = []
        if magic in FAT and struct.unpack_from(">I", data, 4)[0] < 32:
            layout = FAT[magic]
            pick = None
            for i in range(struct.unpack_from(">I", data, 4)[0]):
                arch = struct.unpack_from(layout, data, 8 + i * struct.calcsize(layout))
                self.slices.append(arch[0])
                if arch[0] == CPU_X86_64:
                    pick = data[arch[2]:arch[2] + arch[3]]
            data = pick or b""
        elif data[:4] == MACHO_MAGIC:
            self.slices.append(struct.unpack_from("<I", data, 4)[0])
        self.x86_64 = data[:4] == MACHO_MAGIC and struct.unpack_from("<I", data, 4)[0] == CPU_X86_64
        self.name, self.libraries, self.rpaths = None, [], []
        self.imports, self.exports = [], set()
        self.stubs, self.late = set(), set()
        if self.x86_64:
            self.parse(data)

    def parse(self, d: bytes) -> None:
        self.filetype, commands = struct.unpack_from("<2I", d, 12)
        self.flat = not struct.unpack_from("<I", d, 24)[0] & 0x80
        symtab = trie = None
        at = 32
        for _ in range(commands):
            command, size = struct.unpack_from("<2I", d, at)
            if size < 8 or at + size > len(d):
                raise ValueError(f"{self.path}: damaged load commands")
            text = lambda field: d[at + struct.unpack_from("<I", d, at + field)[0]:at + size].split(b"\0")[0].decode(errors="replace")
            if command in KINDS:
                self.libraries.append((KINDS[command], text(8)))
            elif command == ID_DYLIB:
                self.name = text(8)
            elif command == RPATH:
                self.rpaths.append(text(8))
            elif command == SYMTAB:
                symtab = struct.unpack_from("<4I", d, at + 8)
            elif command in (DYLD_INFO, DYLD_INFO_ONLY):
                trie = struct.unpack_from("<2I", d, at + 40)
            elif command == EXPORTS_TRIE:
                trie = struct.unpack_from("<2I", d, at + 8)
            at += size
        if symtab:
            symbols, count, strings, length = symtab
            table = d[strings:strings + length]
            for i in range(count):
                index, kind, _, description, _ = struct.unpack_from("<IBBHQ", d, symbols + i * 16)
                if kind & 0xE0 or not kind & 1:  # debugging or local
                    continue
                name = table[index:table.find(b"\0", index)].decode(errors="replace")
                if kind & 0x0E in (0, 0x0C):
                    self.imports.append((name, description >> 8, bool(description & 0x40)))
                else:
                    self.exports.add(name)
        if trie and trie[1]:
            self.walk(d[trie[0]:trie[0] + trie[1]])
        self.stubs = {m.decode() for m in STUB.findall(d)}
        self.late = {m.decode() for m in LATE.findall(d)} - {name for _, name in self.libraries} - {self.name}

    def walk(self, t: bytes) -> None:
        def uleb(p):
            value = shift = 0
            while True:
                byte = t[p]
                p += 1
                value |= (byte & 0x7F) << shift
                shift += 7
                if byte < 0x80:
                    return value, p
        pending, seen = [(0, b"")], set()
        while pending:
            p, prefix = pending.pop()
            if p in seen:
                continue
            seen.add(p)
            size, p = uleb(p)
            if size:
                self.exports.add(prefix.decode(errors="replace"))
            p += size
            children = t[p]
            p += 1
            for _ in range(children):
                end = t.index(b"\0", p)
                edge = t[p:end]
                child, p = uleb(end + 1)
                pending.append((child, prefix + edge))


class Closure:
    def __init__(self, root: Path, bundle: Path):
        self.root, self.bundle = root, bundle
        self.load = lru_cache(None)(Image)

    def lookup(self, name: str, loader: Path, executable: Path, rpaths: tuple = ()) -> Path | None:
        if name.startswith("@rpath/"):
            for rpath in rpaths:
                found = self.lookup(rpath.rstrip("/") + name[6:], loader, executable)
                if found:
                    return found
            return None
        for token, base in (("@loader_path/", loader.parent), ("@executable_path/", executable.parent)):
            if name.startswith(token):
                path = base / name[len(token):]
                break
        else:
            path = self.root / name.lstrip("/")
        return path.resolve() if path.is_file() else None

    @lru_cache(None)
    def provides(self, path: Path, symbol: str) -> Path | None:
        """The image that defines `symbol` when bound to `path`, through reexports."""
        image, pending, seen = None, [path], set()
        while pending:
            here = pending.pop(0)
            if here in seen:
                continue
            seen.add(here)
            image = self.load(here)
            if symbol in image.exports:
                return here
            for kind, name in image.libraries:
                if kind == "reexport":
                    target = self.lookup(name, here, here, tuple(image.rpaths))
                    if target:
                        pending.append(target)
        return None

    def images(self) -> list:
        found = []
        paths = [self.bundle] if self.bundle.is_file() else sorted(p for p in self.bundle.rglob("*") if p.is_file() and not p.is_symlink())
        for path in paths:
            with path.open("rb") as f:
                head = f.read(4)
            if head == MACHO_MAGIC or (len(head) == 4 and struct.unpack(">I", head)[0] in FAT):
                found.append(self.load(path.resolve()))
        return found

    def run(self) -> dict:
        images = self.images()
        result = {"images": len(images), "no_x86_64": [], "libraries": defaultdict(lambda: {"kinds": set(), "users": set(), "path": None}),
                  "symbols": defaultdict(lambda: {"users": set(), "weak": True}), "late": defaultdict(set), "ok": 0}
        executables = [i for i in images if i.x86_64 and i.filetype == 2]
        main = self.bundle / "Contents/MacOS"
        default = next((i for i in executables if i.path.parent == main.resolve()), executables[0] if executables else None)
        relative = lambda p: str(p.relative_to(self.bundle.resolve())) if self.bundle.is_dir() else p.name
        for image in images:
            user = relative(image.path)
            if not image.x86_64:
                result["no_x86_64"].append(user)
                continue
            executable = image if image.filetype == 2 or not default else default
            rpaths = tuple(image.rpaths + [r.replace("@loader_path", "@executable_path") for r in executable.rpaths])
            ordinals = []
            for kind, name in image.libraries:
                target = self.lookup(name, image.path, executable.path, rpaths)
                ordinals.append((kind, name, target))
                row = result["libraries"][name]
                row["kinds"].add(kind)
                row["users"].add(user)
                row["path"] = str(target) if target else row["path"]
            for symbol, ordinal, weak in image.imports:
                if image.flat or ordinal in (0xFE, 0xFD, 0xFC) or not ordinal or ordinal > len(ordinals):
                    candidates, bound = [t for _, _, t in ordinals if t] + [i.path for i in executables] + ([image.path] if not ordinal else []), "(flat lookup)"
                else:
                    kind, bound, target = ordinals[ordinal - 1]
                    weak = weak or kind == "weak"
                    candidates = [target] if target else []
                provider = next(filter(None, (self.provides(c, symbol) for c in candidates)), None)
                if provider and symbol.lstrip("_") not in self.load(provider).stubs:
                    result["ok"] += 1
                    continue
                row = result["symbols"][("stub" if provider else "missing", bound, symbol)]
                row["users"].add(user)
                row["weak"] &= weak
            for name in image.late:
                if not self.lookup(name, image.path, executable.path, rpaths):
                    result["late"][name].add(user)
        return {
            "bundle": self.bundle.name, "images": result["images"], "no_x86_64": result["no_x86_64"], "resolved_imports": result["ok"],
            "libraries": [{"name": n, "kinds": sorted(r["kinds"]), "status": "ok" if r["path"] else "missing", "users": sorted(r["users"])}
                          for n, r in sorted(result["libraries"].items())],
            "symbols": [{"status": s, "library": l, "name": n, "weak": r["weak"], "users": sorted(r["users"])}
                        for (s, l, n), r in sorted(result["symbols"].items())],
            "unresolved_late_loads": [{"name": n, "users": sorted(u)} for n, u in sorted(result["late"].items())],
        }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("bundle", type=Path)
    parser.add_argument("--root", type=Path, default=Path("/opt/darling/libexec/darling"))
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    report = Closure(args.root.resolve(), args.bundle).run()
    if args.json:
        args.json.write_text(json.dumps(report, indent=1) + "\n")
    libraries = [l for l in report["libraries"] if l["status"] == "missing"]
    print(f"{report['images']} images, {len(report['no_x86_64'])} without x86_64, {len(report['libraries'])} libraries, {report['resolved_imports']} imports resolved")
    for l in libraries:
        print(f"missing library {l['name']} ({'/'.join(l['kinds'])})")
    for s in report["symbols"]:
        print(f"{s['status']} {'weak ' if s['weak'] else ''}{s['name']} from {s['library']}")
    for l in report["unresolved_late_loads"]:
        print(f"possible late load {l['name']}")
    required = [l for l in libraries if set(l["kinds"]) - {"weak"}] + [s for s in report["symbols"] if s["status"] == "missing" and not s["weak"]]
    return 1 if required or report["no_x86_64"] or not report["images"] else 0


if __name__ == "__main__":
    sys.exit(main())
