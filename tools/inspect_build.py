"""Read-only PE/UE reconnaissance. Writes a report, never loads or patches the game."""

from __future__ import annotations

import argparse
import hashlib
import json
import mmap
import re
import struct
from datetime import datetime, timezone
from pathlib import Path


class PE:
    def __init__(self, data):
        self.data = data
        if self.bytes(0, 2) != b"MZ":
            raise ValueError("Not a PE executable (missing MZ)")
        nt = self.unpack("I", 0x3C)[0]
        if self.bytes(nt, 4) != b"PE\0\0":
            raise ValueError("Missing PE signature")
        self.machine, count, self.timestamp = self.unpack("HHI", nt + 4)
        optional_size = self.unpack("H", nt + 20)[0]
        optional = nt + 24
        if optional_size < 112 or self.unpack("H", optional)[0] != 0x20B:
            raise ValueError("Expected a PE32+ (64-bit) executable")
        self.bytes(optional, optional_size)
        self.entry = self.unpack("I", optional + 16)[0]
        self.image_base = self.unpack("Q", optional + 24)[0]
        self.image_size, self.header_size = self.unpack("II", optional + 56)
        directory_count = self.unpack("I", optional + 108)[0]
        if 112 + directory_count * 8 > optional_size:
            raise ValueError("Data directories extend beyond optional header")
        self.directories = [self.unpack("II", optional + 112 + i * 8)
                            for i in range(directory_count)]
        if not 1 <= count <= 96:
            raise ValueError("Unreasonable PE section count")
        self.sections = []
        for index in range(count):
            offset = optional + optional_size + index * 40
            name, virtual_size, rva, raw_size, raw_offset = self.unpack("8sIIII", offset)
            flags = self.unpack("I", offset + 36)[0]
            if raw_size and raw_offset + raw_size > len(self.data):
                raise ValueError("Section extends beyond file")
            self.sections.append(dict(
                name=name.rstrip(b"\0").decode("ascii", "replace"),
                rva=rva, virtual_size=virtual_size, raw_offset=raw_offset,
                raw_size=raw_size, characteristics=f"0x{flags:08x}"))

    def bytes(self, offset, size):
        if offset < 0 or size < 0 or offset + size > len(self.data):
            raise ValueError(f"PE read outside file at 0x{offset:x}, size {size}")
        return self.data[offset:offset + size]

    def unpack(self, fmt, offset):
        return struct.unpack("<" + fmt, self.bytes(offset, struct.calcsize("<" + fmt)))

    def offset(self, rva, size=1):
        if 0 <= rva and rva + size <= self.header_size:
            self.bytes(rva, size)
            return rva
        for section in self.sections:
            delta = rva - section["rva"]
            if 0 <= delta and delta + size <= section["raw_size"]:
                return section["raw_offset"] + delta
        raise ValueError(f"RVA 0x{rva:x} is not backed by file data")

    def cstring(self, rva):
        start = self.offset(rva)
        end = self.data.find(b"\0", start, min(start + 4096, len(self.data)))
        if end < 0:
            raise ValueError("Unterminated PE string")
        self.offset(rva, end - start + 1)
        return self.bytes(start, end - start).decode("ascii", "replace")

    def exports(self):
        if not self.directories or not self.directories[0][0]:
            return set()
        directory = self.offset(self.directories[0][0], 40)
        count, _, table = self.unpack("III", directory + 24)
        start = self.offset(table, count * 4)
        return {self.cstring(self.unpack("I", start + i * 4)[0]) for i in range(count)}

    def imports(self):
        result = []
        for directory, record_size, delayed in ((1, 20, False), (13, 32, True)):
            if directory >= len(self.directories):
                continue
            rva, size = self.directories[directory]
            if not rva or not size:
                continue
            terminated = False
            for index in range(min(size // record_size, 4096)):
                offset = self.offset(rva + index * record_size, record_size)
                fields = self.unpack("I" * (record_size // 4), offset)
                if not any(fields):
                    terminated = True
                    break
                if delayed and not fields[0] & 1:
                    raise ValueError("Unsupported VA-based delay import descriptor")
                name_rva = fields[1] if delayed else fields[3]
                result.append({"dll": self.cstring(name_rva), "delay_loaded": delayed})
            if not terminated:
                raise ValueError("Unterminated import directory")
        return result

    def candidates(self):
        """Names are search leads, not proof of an exported/reflected API or an address."""
        names = {}
        versions = set()
        patterns = (
            (re.compile(rb"\bLive[A-Za-z0-9_]{2,96}\b"), "ascii"),
            (re.compile(rb"L\0i\0v\0e\0(?:[A-Za-z0-9_]\0){2,96}"), "utf-16-le"),
        )
        relevant = re.compile(r"Player|Plane|Mission|Network|Session|GameMode|GameState|Weapon|Damage|Replay|World|AI")
        for section in self.sections:
            flags = int(section["characteristics"], 16)
            # Section names can be changed by the game's build tooling.
            if not flags & 0x40000000 or not flags & 0x40 or flags & 0x20000000:
                continue
            start = section["raw_offset"]
            end = start + section["raw_size"]
            for pattern, encoding in patterns:
                for match in pattern.finditer(self.data, start, end):
                    value = match.group().decode(encoding)
                    if relevant.search(value):
                        names.setdefault(value, {
                            "name": value,
                            "string_rva": f"0x{section['rva'] + match.start() - start:x}",
                            "encoding": encoding,
                        })
            for literal in (b"++UE5+Release-", "++UE5+Release-".encode("utf-16-le")):
                at = self.data.find(literal, start, end)
                if at >= 0:
                    encoding = "utf-16-le" if b"\0" in literal else "ascii"
                    text = self.bytes(at, min(128, end - at)).decode(encoding, "replace")
                    versions.add(text.split("\0")[0])
        return sorted(versions), sorted(names.values(), key=lambda item: item["name"])


def required_exports():
    native = Path(__file__).resolve().parents[1] / "native"
    source = "\n".join((native / file).read_text(encoding="utf-8")
                       for file in ("bridge.cpp", "rooms.h"))
    direct = set(re.findall(r'"(SteamAPI_\w+)"\s*\)', source))
    rooms = re.findall(r'ROOM_EXPORT\(\w+,\s*"(\w+)",\s*"(\w+)"\)', source)
    return direct | {f"SteamAPI_ISteam{group}_{method}" for group, method in rooms}


def inspect(game_dir: Path):
    game_dir = game_dir.resolve(strict=True)
    exe = game_dir / "Game/Binaries/Win64/AceCombat8.exe"
    with exe.open("rb") as stream:
        hasher = hashlib.sha256()
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            hasher.update(chunk)
        digest = hasher.hexdigest()
        with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
            pe = PE(data)
            versions, candidates = pe.candidates()
            report = {
                "schema": 2,
                "collected_utc": datetime.now(timezone.utc).isoformat(),
                "executable": str(exe),
                "size_bytes": len(data),
                "sha256": digest,
                "machine": f"0x{pe.machine:04x}",
                "pe_timestamp": f"0x{pe.timestamp:08x}",
                "image_base": f"0x{pe.image_base:x}",
                "entry_rva": f"0x{pe.entry:x}",
                "image_size": pe.image_size,
                "sections": pe.sections,
                "imports": pe.imports(),
                "engine_version_strings": versions,
                "candidate_names": candidates,
                "coop_literals": [name for name in (
                    "ALiveAIWingmanPlane", "LiveWingmanManager", "LiveSpawnWingmanExecution",
                    "ALiveReturnVolume", "ALiveReturnLandingPoint", "LiveApproachedReturnVolumeEventTrigger",
                    "LiveHUDColor", "ALiveHUD", "LiveTeamGroup")
                    if any(data.find(name.encode(enc)) >= 0 for enc in ("ascii", "utf-16-le"))],
                "candidate_note": "Searched readable, non-executable initialized data sections. String locations only; not callable function addresses or confirmed class APIs. Missing names do not establish missing features.",
            }
    binaries = exe.parent
    report["existing_loaders"] = [name for name in ("dinput8.dll", "dsound.dll", "dwmapi.dll", "ue4ss/UE4SS.dll")
                                  if (binaries / name).is_file()]
    report["steamworks_dlls"] = [str(path.relative_to(game_dir)) for path in sorted(
        (game_dir / "Engine/Binaries/ThirdParty/Steamworks").glob("**/steam_api64.dll"))]
    required = required_exports()
    report["steam_required_exports"] = sorted(required)
    report["steam_checks"] = []
    for relative in report["steamworks_dlls"]:
        data = (game_dir / relative).read_bytes()
        dll = PE(data)
        report["steam_checks"].append(dict(path=relative, sha256=hashlib.sha256(data).hexdigest(),
                                           machine=hex(dll.machine), missing=sorted(required - dll.exports())))
    manifest = game_dir.parent.parent / "appmanifest_2288340.acf"
    if manifest.is_file():
        values = dict(re.findall(r'"(\w+)"\s+"([^"]*)"', manifest.read_text(encoding="utf-8-sig")))
        if values.get("installdir") == game_dir.name:
            report["steam_build_id"] = values.get("buildid")
            if values.get("LastUpdated", "").isdigit():
                report["steam_updated_utc"] = datetime.fromtimestamp(int(values["LastUpdated"]), timezone.utc).isoformat()
    report["easy_anticheat_directory_present"] = (game_dir / "EasyAntiCheat").is_dir()
    log = binaries / "ue4ss/UE4SS.log"
    report["ue4ss_log_evidence"] = []
    if log.is_file():
        report["ue4ss_log_modified_utc"] = datetime.fromtimestamp(log.stat().st_mtime, timezone.utc).isoformat()
        report["ue4ss_log_predates_exe"] = log.stat().st_mtime < exe.stat().st_mtime
        with log.open(encoding="utf-8", errors="replace") as stream:
            for line in stream:
                if any(marker in line for marker in (
                    "UE4SS - v", "Found EngineVersion:", "Using engine version:", "PS scan successful")):
                    report["ue4ss_log_evidence"].append(line.strip())
        report["ue4ss_log_evidence"] = report["ue4ss_log_evidence"][-16:]
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game_dir", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        game_dir = args.game_dir.resolve(strict=True)
        output = args.output.resolve()
        if output == game_dir or game_dir in output.parents:
            raise ValueError("Report must be outside the game directory")
        report = inspect(game_dir)
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    except (OSError, ValueError, struct.error) as exc:
        parser.exit(1, f"inspect_build: {exc}\n")
    print(f"Report: {output}")
    print(f"SHA256: {report['sha256']}")
    print(f"PE timestamp: {report['pe_timestamp']}; candidate names: {len(report['candidate_names'])}")
    print("Steam build:", report.get("steam_build_id"), "required exports:", len(report["steam_required_exports"]))
    print("Steam DLL checks:", report["steam_checks"])
    if report.get("ue4ss_log_predates_exe"):
        print("WARNING: UE4SS log predates the executable. Historical evidence only.")
    for line in report["ue4ss_log_evidence"]:
        print(line)


if __name__ == "__main__":
    main()
