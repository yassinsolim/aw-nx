#!/usr/bin/env python3
"""The Switch runtime's recorded profile (docs/building.md, "The runtime's profile").

GCC finds a function's counts by a number made from its name and, for one that
is not exported, from the paths of the source and of the object: .gcda files fit
only the checkout they were recorded with. The file kept in switch/pgo/ has the
counts by name instead, and each build makes its own .gcda files from it.

    switch_pgo.py pack <training build folder> <out.json.xz> <folder of .gcda>...
    switch_pgo.py unpack <profile.json.xz> <folder for .gcda> --gcc 15.2.0

pack     reads the .gcno files of a build made with AW_NX_PGO=generate and the
         .gcda files its runs left in sdmc:/aw-nx/pgo; several runs are added up.
unpack   is run by switch/CMakeLists.txt.
"""
import argparse
import json
import lzma
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OBJECTS = "CMakeFiles/aw_nx.dir"
TAG_FUNCTION, TAG_ARCS, TAG_SUMMARY = 0x01000000, 0x01A10000, 0xA1000000


def _table():
    out = []
    for byte in range(256):
        value = byte << 24
        for _ in range(8):
            value = ((value << 1) ^ (0x04C11DB7 if value & 0x80000000 else 0)) & 0xFFFFFFFF
        out.append(value)
    return out


CRC = _table()


def crc(value, text):
    """GCC's crc32_string: the bytes and the zero that ends them."""
    for byte in text.encode() + b"\0":
        value = ((value << 8) & 0xFFFFFFFF) ^ CRC[(value >> 24) ^ byte]
    return value


def ident(name, source=None, unit=None):
    """coverage_compute_profile_id: `source` and `unit` only for a function that is not exported."""
    value = crc(0, name) if source is None else crc(crc(crc(0, source), name), unit)
    return (value & 0x7FFFFFFF) or 1


def version(gcc):
    """GCOV_VERSION of a release: 15.2.0 is B52*."""
    major, minor = (int(part) for part in gcc.split(".")[:2])
    text = f"{chr(ord('A') + major // 10)}{major % 10}{minor}*"
    return struct.unpack(">I", text.encode())[0]


def gcda_name(unit):
    """The file GCC looks for: the object's path in the build folder without its .o, '#' for '/'."""
    return unit.replace("/", "#") + ".gcda"


def records(data, magic):
    """(tag, payload, length) of a gcov file's records, after its header."""
    if len(data) < 16 or data[:4][::-1] != magic:
        raise ValueError("not a gcov file")
    at = 16
    if magic == b"gcno":   # the working folder's name and one flag
        at += 4 + struct.unpack_from("<I", data, at)[0] + 4
    while at + 8 <= len(data):
        tag, length = struct.unpack_from("<Ii", data, at)
        at += 8
        if not tag:
            break
        size = max(length, 0)      # a negative length: that many bytes of counters, all zero
        yield tag, data[at:at + size], length
        at += size


def notes(path):
    """{ident: (name, source)} of a .gcno file."""
    def string(payload, at):
        size = struct.unpack_from("<I", payload, at)[0]
        return payload[at + 4:at + 4 + size].split(b"\0")[0].decode(), at + 4 + size
    out = {}
    for tag, payload, _ in records(path.read_bytes(), b"gcno"):
        if tag == TAG_FUNCTION:
            name, at = string(payload, 12)
            source, _ = string(payload, at + 4)
            out[struct.unpack_from("<I", payload)[0]] = name, source
    return out


def counts(path):
    """(runs, sum_max, {ident: (lineno, cfg, counters)}) of a .gcda file, functions that ran only."""
    runs = largest = 0
    out, function = {}, None
    for tag, payload, length in records(path.read_bytes(), b"gcda"):
        if tag == TAG_SUMMARY:
            runs, largest = struct.unpack("<II", payload)
        elif tag == TAG_FUNCTION:
            function = struct.unpack("<III", payload) if payload else None
        elif tag == TAG_ARCS and function and length > 0:
            out[function[0]] = function[1], function[2], struct.unpack(f"<{length // 8}q", payload)
    return runs, largest, out


def under(path):
    """A source's path in the checkout, or as it is for one outside (the toolchain's headers)."""
    return Path(path).relative_to(ROOT).as_posix() if Path(path).is_relative_to(ROOT) else path


def pack(build, out, folders):
    build = build.resolve()
    units, lost = {}, 0
    for note in sorted((build / OBJECTS).rglob("*.gcno")):
        # <build>/CMakeFiles/aw_nx.dir/<the checkout's path>/runtime/gpu/gpu.gcno:
        # devkitPro's toolchain file replaces the source's extension.
        unit = note.relative_to(build).as_posix().removesuffix(".gcno")
        names = notes(note)
        runs = largest = 0
        functions = {}
        for path in (folder / gcda_name(unit) for folder in folders):
            if not path.is_file():
                continue
            run, most, ran = counts(path)
            runs += run
            largest += most
            for number, (lineno, cfg, values) in ran.items():
                name, where = names.get(number, ("", ""))
                if number == ident(name):
                    where = None
                elif number == ident(name, where, unit):
                    where = under(where)
                else:
                    lost += 1
                    continue
                before = functions.get((name, where))
                if before:
                    values = [a + b for a, b in zip(before[2], values, strict=True)]
                functions[name, where] = lineno, cfg, list(values)
        if functions:
            units[under("/" + unit[len(OBJECTS) + 1:])] = dict(
                runs=runs, max=largest,
                functions=[[*key, *functions[key]] for key in sorted(functions, key=lambda k: (k[0], k[1] or ""))])
    if not units:
        sys.exit("no counts: the .gcda files are of another build")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(lzma.compress(json.dumps(units, separators=(",", ":")).encode(), preset=9))
    print(f"{out}: {sum(len(u['functions']) for u in units.values())} functions of {len(units)} sources, "
          f"{out.stat().st_size} bytes; {lost} of no known name left out")


def unpack(profile, out, gcc):
    wanted = {}
    for source, counted in json.loads(lzma.decompress(profile.read_bytes())).items():
        unit = f"{OBJECTS}{ROOT.as_posix()}/{source}"
        data = bytearray(b"adcg" + struct.pack("<III", version(gcc), 0, 0))
        data += struct.pack("<IiII", TAG_SUMMARY, 8, counted["runs"], min(counted["max"], 0xFFFFFFFF))
        for name, where, lineno, cfg, values in counted["functions"]:
            if where is not None and not where.startswith("/"):
                where = f"{ROOT.as_posix()}/{where}"
            data += struct.pack("<IiIII", TAG_FUNCTION, 12, ident(name, where, unit), lineno, cfg)
            data += struct.pack(f"<Ii{len(values)}q", TAG_ARCS, 8 * len(values), *values)
        wanted[gcda_name(unit)] = bytes(data + struct.pack("<I", 0))
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("*.gcda"):
        if old.name not in wanted:
            old.unlink()
    for name, data in wanted.items():     # an unchanged file keeps its time: no rebuild
        path = out / name
        if not path.is_file() or path.read_bytes() != data:
            path.write_bytes(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="action", required=True)
    p = sub.add_parser("pack")
    p.add_argument("build", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("folders", type=Path, nargs="+")
    p = sub.add_parser("unpack")
    p.add_argument("profile", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--gcc", required=True)
    args = parser.parse_args()
    if args.action == "pack":
        pack(args.build, args.out, args.folders)
    else:
        unpack(args.profile, args.out, args.gcc)


if __name__ == "__main__":
    main()
