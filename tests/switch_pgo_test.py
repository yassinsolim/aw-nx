"""The Switch runtime's profile (tools/switch_pgo.py): counts recorded in one checkout
have to reach the same functions in another. A wrong number would not fail a build:
GCC would leave the function without its counts and say nothing. The numbers and the
version below are aarch64-none-elf-g++ 15.2.0's own; no toolchain is needed."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import switch_pgo as pgo  # noqa: E402

PUBLIC, HIDDEN = "_Z3runiPFiiE", "_ZN12_GLOBAL__N_1L3hidEi"
HEADER = struct.pack("<III", pgo.version("15.2.0"), 0, 0)


def text(value):
    data = value.encode() + b"\0"
    return struct.pack("<I", len(data)) + data


def note(functions):
    data = b"oncg" + HEADER + text("/build") + struct.pack("<I", 0)
    for number, name, source in functions:
        body = struct.pack("<III", number, 1, 2) + text(name) + struct.pack("<I", 0) + text(source)
        data += struct.pack("<Ii", pgo.TAG_FUNCTION, len(body)) + body
    return data


def gcda(largest, functions):
    data = b"adcg" + HEADER + struct.pack("<IiII", pgo.TAG_SUMMARY, 8, 1, largest)
    for number, values in functions:
        data += struct.pack("<IiIII", pgo.TAG_FUNCTION, 12, number, 1, 2)
        if any(values):
            data += struct.pack(f"<Ii{len(values)}q", pgo.TAG_ARCS, 8 * len(values), *values)
        else:
            data += struct.pack("<Ii", pgo.TAG_ARCS, -8 * len(values))
    return data + struct.pack("<I", 0)


class SwitchPgo(unittest.TestCase):
    def test_numbers_are_the_compilers(self):
        self.assertEqual(pgo.ident(PUBLIC), 279217941)
        self.assertEqual(pgo.ident(HIDDEN, "../gpu/a.cpp", "CMakeFiles/aw_nx.dir/root/opusnx/pgotest/gpu/a.cpp"),
                         447999274)
        self.assertEqual(pgo.version("15.2.0"), 0x4235322A)

    def test_counts_follow_the_functions_to_another_checkout(self):
        source, header = "runtime/gpu/a.cpp", "/opt/devkitpro/include/x.h"
        with tempfile.TemporaryDirectory() as scratch:
            scratch = Path(scratch).resolve()
            build, first, second, out = (scratch / n for n in ("build", "first", "second", "out"))
            unit = f"{pgo.OBJECTS}/one/tree/runtime/gpu/a"
            hidden = pgo.ident(HIDDEN, f"/one/tree/{source}", unit)
            inline = pgo.ident("_ZL1xv", header, unit)
            idle = pgo.ident("_Z4idlev")
            path = build / f"{unit}.gcno"
            path.parent.mkdir(parents=True)
            path.write_bytes(note([(pgo.ident(PUBLIC), PUBLIC, f"/one/tree/{source}"),
                                   (hidden, HIDDEN, f"/one/tree/{source}"),
                                   (inline, "_ZL1xv", header), (idle, "_Z4idlev", f"/one/tree/{source}")]))
            for folder, largest, functions in (
                    (first, 70, [(pgo.ident(PUBLIC), (5, 70)), (hidden, (1, 2)), (idle, (0, 0))]),
                    (second, 9, [(pgo.ident(PUBLIC), (0, 9)), (inline, (4,)), (idle, (0, 0))])):
                folder.mkdir()
                (folder / pgo.gcda_name(unit)).write_bytes(gcda(largest, functions))
            profile = scratch / "p.json.xz"
            with mock.patch.object(pgo, "ROOT", Path("/one/tree")), mock.patch("builtins.print"):
                pgo.pack(build, profile, [first, second])
            with mock.patch.object(pgo, "ROOT", Path("/elsewhere")):
                pgo.unpack(profile, out, "15.2.0")
            moved = f"{pgo.OBJECTS}/elsewhere/runtime/gpu/a"
            self.assertEqual([p.name for p in out.iterdir()], [pgo.gcda_name(moved)])
            runs, largest, found = pgo.counts(out / pgo.gcda_name(moved))
            self.assertEqual((runs, largest), (2, 79))
            self.assertEqual(found, {
                pgo.ident(PUBLIC): (1, 2, (5, 79)),
                pgo.ident(HIDDEN, f"/elsewhere/{source}", moved): (1, 2, (1, 2)),
                pgo.ident("_ZL1xv", header, moved): (1, 2, (4,))})


if __name__ == "__main__":
    unittest.main()
