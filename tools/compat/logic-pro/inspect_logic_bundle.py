#!/usr/bin/env python3
"""Inspect a Logic Pro bundle and emit a deterministic P005 target manifest.

The inspector does not need macOS. It can read a normal directory or the APFS
volume of a UDIF image through the optional ``pyfsapfs`` binding. It hashes
every regular file, detects Mach-O by magic rather than by extension, and
parses every fat slice's CPU type, minimum-OS load commands, linkage and code
signature. Proprietary file contents are never written to the manifest; only
paths, sizes and hashes are.

Example (already-extracted APFS partition):
    python tools/compat/logic-pro/inspect_logic_bundle.py \
        --apfs-image .cache/p005/LogicAPFS.img \
        --app "Logic Pro.app" --dmg "Logic Pro .dmg" \
        --artifact-size 1731643233 \
        --artifact-sha256 <sha256> \
        --acquisition "project-owner-supplied licensed copy" \
        --output docs/compat/logic-pro/evidence/P005/macho-inventory.json

Example (mounted macOS app):
    python ... --app "/Applications/Logic Pro.app" --output .../macho-inventory.json
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import plistlib
import stat
import struct
import sys
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Callable

SCHEMA = "darling.p005.macho-inventory.v1"
TOOL_VERSION = "1.0.0"

CPU_ARCH = {
    7: "i386",
    0x01000007: "x86_64",
    12: "arm",
    0x0100000C: "arm64",
    0x0200000C: "arm64_32",
    18: "ppc",
    0x01000012: "ppc64",
}
PLATFORM = {
    1: "macOS",
    2: "iOS",
    3: "tvOS",
    4: "watchOS",
    5: "bridgeOS",
    6: "macCatalyst",
    7: "iOSSimulator",
    8: "tvOSSimulator",
    9: "watchOSSimulator",
    10: "driverKit",
    11: "visionOS",
    12: "visionOSSimulator",
}
FILETYPE = {
    1: "object",
    2: "execute",
    3: "fvmlib",
    4: "core",
    5: "preload",
    6: "dylib",
    7: "dylinker",
    8: "bundle",
    9: "dylib_stub",
    10: "dsym",
    11: "kext_bundle",
    12: "fileset",
}
LOAD_DYLIB = {
    0xC: "load",
    0xD: "id",
    0x18 | 0x80000000: "weak",
    0x1F | 0x80000000: "reexport",
    0x20 | 0x80000000: "lazy",
    0x23 | 0x80000000: "upward",
}
MACHO_MAGICS = {
    b"\xcf\xfa\xed\xfe": (64, "little"),
    b"\xfe\xed\xfa\xcf": (64, "big"),
    b"\xce\xfa\xed\xfe": (32, "little"),
    b"\xfe\xed\xfa\xce": (32, "big"),
}
FAT_MAGICS = {
    b"\xca\xfe\xba\xbe": (32, "big"),
    b"\xbe\xba\xfe\xca": (32, "little"),
    b"\xca\xfe\xba\xbf": (64, "big"),
    b"\xbf\xba\xfe\xca": (64, "little"),
}
CSMAGIC_EMBEDDED_SIGNATURE = 0xFADE0CC0
CSMAGIC_CODEDIRECTORY = 0xFADE0C02
CSSLOT_CODEDIRECTORY = 0
CSSLOT_ALTERNATE_CODEDIRECTORY = 0x1000
CSSLOT_ALTERNATE_CODEDIRECTORY_MAX = 0x1005
CSSLOT_ENTITLEMENTS = 5
CSSLOT_DER_ENTITLEMENTS = 7
BUNDLE_SUFFIXES = (".app", ".framework", ".xpc", ".appex", ".bundle", ".plugin", ".component", ".mdimporter")


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def arch_name(cputype: int, cpusubtype: int) -> str:
    base = CPU_ARCH.get(cputype, f"cpu_{cputype:#x}")
    if cputype == 0x0100000C and (cpusubtype & 0x00FFFFFF) == 2:
        return "arm64e"
    return base


def version_string(value: int) -> str:
    return f"{(value >> 16) & 0xFFFF}.{(value >> 8) & 0xFF}.{value & 0xFF}"


def c_string(blob: bytes, offset: int) -> str | None:
    if offset <= 0 or offset >= len(blob):
        return None
    end = blob.find(b"\x00", offset)
    if end < 0:
        return None
    return blob[offset:end].decode("utf-8", "replace")


@dataclass
class Entry:
    rel: str
    kind: str  # file, dir, symlink
    size: int
    link_target: str | None
    read: Callable[[int, int], bytes]


class DirectorySource:
    def __init__(self, app: Path):
        self.root = app.resolve()
        if not self.root.is_dir():
            raise SystemExit(f"not a directory: {app}")

    def walk(self) -> list[Entry]:
        entries: list[Entry] = []
        base = self.root

        def visit(directory: Path, prefix: str) -> None:
            with os.scandir(directory) as it:
                for item in sorted(it, key=lambda x: x.name):
                    rel = f"{prefix}/{item.name}" if prefix else item.name
                    info = item.stat(follow_symlinks=False)
                    mode = info.st_mode
                    if stat.S_ISLNK(mode):
                        entries.append(Entry(rel, "symlink", 0, os.readlink(item.path), lambda o, n, p=item.path: b""))
                    elif stat.S_ISDIR(mode):
                        entries.append(Entry(rel, "dir", 0, None, lambda o, n: b""))
                        visit(Path(item.path), rel)
                    elif stat.S_ISREG(mode):
                        size = info.st_size

                        def reader(offset: int, count: int, path: str = item.path) -> bytes:
                            with open(path, "rb") as handle:
                                handle.seek(offset)
                                return handle.read(count)

                        entries.append(Entry(rel, "file", size, None, reader))
                    else:
                        entries.append(Entry(rel, "special", 0, None, lambda o, n: b""))
        visit(base, "")
        return entries


class ApfsSource:
    def __init__(self, image: Path, volume_index: int = 0):
        try:
            import pyfsapfs  # type: ignore
        except ImportError as exc:
            raise SystemExit("pyfsapfs is required for --apfs-image") from exc
        path = os.path.abspath(image).replace("/", os.sep)
        self.container = pyfsapfs.open(path)
        if volume_index < 0 or volume_index >= self.container.number_of_volumes:
            raise SystemExit(f"volume index {volume_index} outside 0..{self.container.number_of_volumes - 1}")
        self.volume = self.container.get_volume(volume_index)
        self.entries: dict[str, object] = {}
        self._index(self.volume.get_root_directory(), "")

    def _index(self, node, prefix: str) -> None:
        for index in range(node.number_of_sub_file_entries):
            child = node.get_sub_file_entry(index)
            name = child.name
            if name in (".", ".."):
                continue
            rel = f"{prefix}/{name}" if prefix else name
            mode = child.file_mode & 0o170000
            if mode == 0o040000:
                self.entries[rel] = child
                self._index(child, rel)
            else:
                self.entries[rel] = child

    def walk(self) -> list[Entry]:
        entries: list[Entry] = []
        for rel, node in self.entries.items():
            mode = node.file_mode & 0o170000
            if mode == 0o040000:
                entries.append(Entry(rel, "dir", 0, None, lambda o, n: b""))
            elif mode == 0o120000:
                entries.append(Entry(rel, "symlink", 0, node.symbolic_link_target, lambda o, n: b""))
            elif mode == 0o100000:
                size = node.size

                def reader(offset: int, count: int, target=node) -> bytes:
                    target.seek_offset(offset)
                    return target.read_buffer(count)

                entries.append(Entry(rel, "file", size, None, reader))
            else:
                entries.append(Entry(rel, "special", 0, None, lambda o, n: b""))
        return entries

    def path_entry(self, rel: str):
        node = self.entries.get(rel)
        if node is None or (node.file_mode & 0o170000) != 0o100000:
            return None
        return node


def hash_entry(entry: Entry, chunk: int = 8 * 1024 * 1024) -> str:
    digest = hashlib.sha256()
    offset = 0
    while offset < entry.size:
        block = entry.read(offset, min(chunk, entry.size - offset))
        if not block:
            raise RuntimeError(f"short read at {offset} in {entry.rel}")
        digest.update(block)
        offset += len(block)
    return digest.hexdigest()


def parse_code_signature(blob: bytes) -> dict:
    result: dict = {
        "superblob_magic": None,
        "code_directories": [],
        "entitlement_keys": [],
        "has_entitlements": False,
        "hardened_runtime": False,
    }
    if len(blob) < 12:
        result["error"] = "short code signature"
        return result
    magic, length, count = struct.unpack_from(">III", blob, 0)
    result["superblob_magic"] = f"0x{magic:08x}"
    if magic != CSMAGIC_EMBEDDED_SIGNATURE:
        result["error"] = "not an embedded signature superblob"
        return result
    if length > len(blob) or count > 64:
        result["error"] = "invalid superblob length/count"
        return result
    wanted = {CSSLOT_CODEDIRECTORY, CSSLOT_ENTITLEMENTS, CSSLOT_DER_ENTITLEMENTS}
    wanted.update(range(CSSLOT_ALTERNATE_CODEDIRECTORY, CSSLOT_ALTERNATE_CODEDIRECTORY_MAX + 1))
    for index in range(count):
        slot_type, offset = struct.unpack_from(">II", blob, 12 + index * 8)
        if offset >= len(blob):
            continue
        if slot_type in wanted and slot_type != CSSLOT_ENTITLEMENTS and slot_type != CSSLOT_DER_ENTITLEMENTS:
            cd = blob[offset:]
            if len(cd) < 44:
                continue
            cd_magic, cd_length, cd_version, flags = struct.unpack_from(">IIII", cd, 0)
            identifier_offset = struct.unpack_from(">I", cd, 20)[0]
            team_offset = struct.unpack_from(">I", cd, 48)[0] if cd_version >= 0x20200 and len(cd) >= 52 else 0
            cd_hash = hashlib.sha256(cd[:cd_length]).hexdigest() if 0 < cd_length <= len(cd) else None
            record = {
                "slot": slot_type,
                "magic": f"0x{cd_magic:08x}",
                "length": cd_length,
                "version": f"0x{cd_version:x}",
                "flags": f"0x{flags:x}",
                "identifier": c_string(cd, identifier_offset),
                "team_id": c_string(cd, team_offset),
                "cdhash_sha256": cd_hash,
                "cdhash_display": cd_hash[:40] if cd_hash else None,
                "hardened_runtime": bool(flags & 0x10000),
            }
            result["code_directories"].append(record)
            if flags & 0x10000:
                result["hardened_runtime"] = True
        elif slot_type == CSSLOT_ENTITLEMENTS:
            raw = blob[offset:]
            end = raw.find(b"\x00")
            if end >= 0:
                raw = raw[:end]
            try:
                value = plistlib.loads(raw)
                if isinstance(value, dict):
                    result["entitlement_keys"] = sorted(value)
                    result["has_entitlements"] = True
            except Exception:
                result["entitlement_keys"] = []
        elif slot_type == CSSLOT_DER_ENTITLEMENTS:
            result["has_der_entitlements"] = True
    return result


def parse_thin(entry: Entry, offset: int, size: int) -> dict:
    header = entry.read(offset, min(size, 32))
    if len(header) < 28:
        return {"error": "short Mach-O header"}
    magic = header[:4]
    bits, endian = MACHO_MAGICS[magic]
    fmt = "<" if endian == "little" else ">"
    if bits == 64:
        if len(header) < 32:
            return {"error": "short 64-bit Mach-O header"}
        cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags = struct.unpack_from(fmt + "iiIIII", header, 4)
        header_size = 32
    else:
        cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags = struct.unpack_from(fmt + "iiIIII", header, 4)
        header_size = 28
    if ncmds > 100000 or sizeofcmds > 64 * 1024 * 1024 or header_size + sizeofcmds > size:
        return {"error": "invalid load command table"}
    commands = entry.read(offset + header_size, sizeofcmds)
    if len(commands) != sizeofcmds:
        return {"error": "short load command table"}
    record: dict = {
        "arch": arch_name(cputype, cpusubtype),
        "cputype": f"0x{cputype & 0xFFFFFFFF:08x}",
        "cpusubtype": f"0x{cpusubtype & 0xFFFFFFFF:08x}",
        "cpusubtype_base": f"0x{cpusubtype & 0x00FFFFFF:06x}",
        "filetype": FILETYPE.get(filetype, f"filetype_{filetype}"),
        "flags": f"0x{flags:08x}",
        "offset": offset,
        "size": size,
        "build_version": None,
        "version_min": None,
        "dylibs": [],
        "rpaths": [],
        "uuid": None,
        "code_signature": None,
    }
    cursor = 0
    for _ in range(ncmds):
        if cursor + 8 > len(commands):
            record["error"] = "truncated load command"
            break
        cmd, cmdsize = struct.unpack_from(fmt + "II", commands, cursor)
        if cmdsize < 8 or cursor + cmdsize > len(commands):
            record["error"] = "invalid load command size"
            break
        body = commands[cursor: cursor + cmdsize]
        if cmd == 0x32 and cmdsize >= 24:
            platform, minos, sdk, ntools = struct.unpack_from(fmt + "IIII", body, 8)
            tools = []
            for index in range(min(ntools, (cmdsize - 24) // 8)):
                tool, version = struct.unpack_from(fmt + "II", body, 24 + index * 8)
                tools.append({"tool": tool, "version": version_string(version)})
            record["build_version"] = {
                "platform": PLATFORM.get(platform, str(platform)),
                "platform_id": platform,
                "minos": version_string(minos),
                "sdk": version_string(sdk),
                "tools": tools,
            }
        elif cmd == 0x24 and cmdsize >= 16:
            version, sdk = struct.unpack_from(fmt + "II", body, 8)
            record["version_min"] = {"minos": version_string(version), "sdk": version_string(sdk)}
        elif cmd in LOAD_DYLIB and cmdsize >= 12:
            name_offset = struct.unpack_from(fmt + "I", body, 8)[0]
            name = c_string(body, name_offset)
            if name:
                record["dylibs"].append({"kind": LOAD_DYLIB[cmd], "path": name})
        elif cmd == (0x1C | 0x80000000) and cmdsize >= 12:
            path_offset = struct.unpack_from(fmt + "I", body, 8)[0]
            path = c_string(body, path_offset)
            if path:
                record["rpaths"].append(path)
        elif cmd == 0x1B and cmdsize >= 24:
            record["uuid"] = body[8:24].hex()
        elif cmd == 0x1D and cmdsize >= 16:
            dataoff, datasize = struct.unpack_from(fmt + "II", body, 8)
            record["code_signature"] = {"dataoff": dataoff, "datasize": datasize, "parsed": None}
        cursor += cmdsize
    signature = record.get("code_signature")
    if signature and signature["datasize"] > 0 and signature["dataoff"] + signature["datasize"] <= size:
        blob = entry.read(offset + signature["dataoff"], min(signature["datasize"], 32 * 1024 * 1024))
        signature["parsed"] = parse_code_signature(blob)
    if record.get("build_version") and record.get("version_min"):
        record["minimum_os_conflict"] = (
            record["build_version"]["minos"] != record["version_min"]["minos"]
        )
    return record


def parse_macho(entry: Entry, head: bytes, digest: str) -> dict:
    record: dict = {
        "path": entry.rel,
        "size": entry.size,
        "sha256": digest,
        "fat": None,
        "slices": [],
        "errors": [],
    }
    if len(head) < 8:
        record["errors"].append("short Magic")
        return record
    magic = head[:4]
    if magic in FAT_MAGICS:
        bits, endian = FAT_MAGICS[magic]
        fmt = ">" if endian == "big" else "<"
        count = struct.unpack_from(fmt + "I", head, 4)[0]
        entry_size = 32 if bits == 64 else 20
        record["fat"] = {"magic": magic.hex(), "bits": bits, "endian": endian, "count": count}
        if count > 32 or 8 + count * entry_size > entry.size:
            record["errors"].append("invalid fat slice count")
            return record
        table = entry.read(0, 8 + count * entry_size)
        for index in range(count):
            base = 8 + index * entry_size
            if bits == 64:
                cputype, cpusubtype, offset, size, _align = struct.unpack_from(fmt + "IIQQI", table, base)
            else:
                cputype, cpusubtype, offset, size, _align = struct.unpack_from(fmt + "IIIII", table, base)
            if offset + size > entry.size or size < 28:
                record["errors"].append(f"slice {index} outside file")
                continue
            slice_record = parse_thin(entry, offset, size)
            slice_record["index"] = index
            slice_record.setdefault("cputype", f"0x{cputype:08x}")
            slice_record.setdefault("cpusubtype", f"0x{cpusubtype:08x}")
            slice_record.setdefault("arch", arch_name(cputype, cpusubtype))
            record["slices"].append(slice_record)
    elif magic in MACHO_MAGICS:
        slice_record = parse_thin(entry, 0, entry.size)
        slice_record["index"] = 0
        record["slices"].append(slice_record)
    else:
        record["errors"].append("not a Mach-O")
    return record


def bundle_info(entry_by_rel: dict[str, Entry], bundle_rel: str) -> dict | None:
    candidates = []
    if bundle_rel.endswith(".app") or bundle_rel.endswith(".xpc") or bundle_rel.endswith(".appex") or bundle_rel.endswith(".bundle") or bundle_rel.endswith(".plugin") or bundle_rel.endswith(".component") or bundle_rel.endswith(".mdimporter"):
        candidates.extend([f"{bundle_rel}/Contents/Info.plist", f"{bundle_rel}/Info.plist"])
    if bundle_rel.endswith(".framework"):
        candidates.extend([
            f"{bundle_rel}/Versions/A/Resources/Info.plist",
            f"{bundle_rel}/Resources/Info.plist",
            f"{bundle_rel}/Versions/Current/Resources/Info.plist",
        ])
    for candidate in candidates:
        entry = entry_by_rel.get(candidate)
        if entry is None or entry.kind != "file" or entry.size == 0:
            continue
        raw = entry.read(0, entry.size)
        try:
            value = plistlib.loads(raw)
        except Exception:
            continue
        if not isinstance(value, dict):
            continue
        return {
            "path": candidate,
            "sha256": sha256_bytes(raw),
            "bundle_id": value.get("CFBundleIdentifier"),
            "short_version": value.get("CFBundleShortVersionString"),
            "build_version": value.get("CFBundleVersion"),
            "executable": value.get("CFBundleExecutable"),
            "minimum_os": value.get("LSMinimumSystemVersion"),
            "minimum_os_by_arch": value.get("LSMinimumSystemVersionByArchitecture"),
            "architecture_priority": value.get("LSArchitecturePriority"),
            "requires_native_execution": value.get("LSRequiresNativeExecution"),
            "supported_platforms": value.get("CFBundleSupportedPlatforms"),
            "dt_platform": value.get("DTPlatformName"),
            "dt_sdk": value.get("DTSDKName"),
        }
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--app", help="path to a mounted Logic Pro.app")
    source.add_argument("--apfs-image", help="path to a raw APFS partition image")
    parser.add_argument("--volume", type=int, default=0, help="APFS volume index")
    parser.add_argument("--app-path", default="Logic Pro.app", help="bundle path inside the APFS volume")
    parser.add_argument("--dmg", help="original UDIF container, hashed as the acquisition artifact")
    parser.add_argument("--artifact-size", type=int)
    parser.add_argument("--artifact-sha256")
    parser.add_argument("--acquisition", default="not recorded")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    if args.apfs_image:
        provider = ApfsSource(Path(args.apfs_image), args.volume)
        app_rel = args.app_path.strip("/")
    else:
        app_dir = Path(args.app)
        provider = DirectorySource(app_dir)
        app_rel = ""

    entries = provider.walk()
    by_rel = {entry.rel: entry for entry in entries}
    if app_rel:
        prefix = app_rel + "/"
        scoped = [entry for entry in entries if entry.rel == app_rel or entry.rel.startswith(prefix)]
        if not scoped:
            raise SystemExit(f"bundle not found in image: {app_rel}")
    else:
        scoped = entries

    info = bundle_info(by_rel, app_rel) if app_rel else None
    if info is None and app_rel:
        raise SystemExit("bundle Info.plist not found or unreadable")

    tree = hashlib.sha256()
    macho: list[dict] = []
    bundle_plists: list[dict] = []
    counts = {"files": 0, "directories": 0, "symlinks": 0, "special": 0}
    total_bytes = 0
    for entry in sorted(scoped, key=lambda item: item.rel):
        rel = entry.rel
        if entry.kind == "dir":
            counts["directories"] += 1
            tree.update(b"D\0" + rel.encode("utf-8") + b"\0")
            continue
        if entry.kind == "symlink":
            counts["symlinks"] += 1
            target = entry.link_target or ""
            tree.update(b"L\0" + rel.encode("utf-8") + b"\0" + target.encode("utf-8") + b"\0")
            continue
        if entry.kind != "file":
            counts["special"] += 1
            tree.update(b"S\0" + rel.encode("utf-8") + b"\0")
            continue
        counts["files"] += 1
        total_bytes += entry.size
        digest = hash_entry(entry)
        tree.update(b"F\0" + rel.encode("utf-8") + b"\0" + str(entry.size).encode("ascii") + b"\0" + digest.encode("ascii") + b"\0")
        if entry.size >= 8:
            head = entry.read(0, min(entry.size, 8 + 32 * 32))
            if head[:4] in MACHO_MAGICS or head[:4] in FAT_MAGICS:
                record = parse_macho(entry, head, digest)
                if record["slices"]:
                    macho.append(record)

    for entry in sorted(scoped, key=lambda item: item.rel):
        if entry.kind == "dir" and entry.rel.endswith(BUNDLE_SUFFIXES):
            record = bundle_info(by_rel, entry.rel)
            if record:
                bundle_plists.append(record)

    arch_counts: dict[str, int] = {}
    platform_counts: dict[str, int] = {}
    x86_64_paths: list[str] = []
    arm64_paths: list[str] = []
    non_universal: list[str] = []
    non_macos: list[str] = []
    for record in macho:
        arches = [item.get("arch") for item in record["slices"]]
        for arch in arches:
            if arch:
                arch_counts[arch] = arch_counts.get(arch, 0) + 1
        has_x86 = "x86_64" in arches
        has_arm = "arm64" in arches or "arm64e" in arches
        if has_x86:
            x86_64_paths.append(record["path"])
        if has_arm:
            arm64_paths.append(record["path"])
        if not (has_x86 and has_arm):
            non_universal.append(record["path"])
        for item in record["slices"]:
            build = item.get("build_version")
            if build:
                platform = build.get("platform") or "unknown"
                platform_counts[platform] = platform_counts.get(platform, 0) + 1
                # Mac Catalyst code is a supported macOS-adjacent platform; it
                # is recorded separately rather than treated as a foreign OS.
                if platform not in ("macOS", "macCatalyst"):
                    non_macos.append(f"{record['path']}:{item.get('arch')}:{platform}")

    artifact = None
    if args.dmg:
        artifact = {
            "file_name": Path(args.dmg).name,
            "size_bytes": args.artifact_size if args.artifact_size is not None else Path(args.dmg).stat().st_size,
            "sha256": args.artifact_sha256 if args.artifact_sha256 else hash_file(Path(args.dmg)),
            "acquisition": args.acquisition,
        }

    output = {
        "schema": SCHEMA,
        "phase": "P005",
        "generated_at": datetime.now(timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z"),
        "tool": {"name": Path(__file__).name, "version": TOOL_VERSION, "sha256": sha256_bytes(Path(__file__).read_bytes())},
        "artifact": artifact,
        "bundle": {
            "path": app_rel or Path(args.app).name,
            "info": info,
            "support_files": support_files(by_rel, app_rel),
        },
        "summary": {
            "file_count": counts["files"],
            "directory_count": counts["directories"],
            "symlink_count": counts["symlinks"],
            "special_count": counts["special"],
            "total_file_bytes": total_bytes,
            "tree_sha256": tree.hexdigest(),
            "mach_o_count": len(macho),
            "arch_counts": dict(sorted(arch_counts.items())),
            "platform_counts": dict(sorted(platform_counts.items())),
            "x86_64_count": len(x86_64_paths),
            "arm64_count": len(arm64_paths),
            "non_universal": non_universal,
            "non_macos_platforms": non_macos,
        },
        "mach_o": macho,
        "bundle_info": bundle_plists,
    }
    destination = Path(args.output)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(json.dumps(output, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"wrote {destination} ({len(macho)} Mach-O, {counts['files']} files)")
    return 0


def support_files(entries: dict[str, Entry], app_rel: str) -> dict:
    result: dict[str, dict] = {}
    for suffix in ("Contents/_MASReceipt/receipt", "Contents/_CodeSignature/CodeResources", "Contents/embedded.provisionprofile", "Contents/CodeResources"):
        rel = f"{app_rel}/{suffix}" if app_rel else suffix
        entry = entries.get(rel)
        if entry is None:
            result[suffix] = {"present": False, "size": 0, "sha256": None}
        elif entry.kind == "file":
            result[suffix] = {"present": True, "size": entry.size, "sha256": hash_entry(entry) if entry.size else None}
        else:
            result[suffix] = {"present": True, "size": entry.size, "sha256": None, "kind": entry.kind}
    return result


def hash_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(8 * 1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


if __name__ == "__main__":
    sys.exit(main())
