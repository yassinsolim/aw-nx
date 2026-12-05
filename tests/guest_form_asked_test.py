#!/usr/bin/env python3
"""A build that asks for a memory form and is not given it does not compile.

switch/ppc/CMakeLists.txt tells the recompiled code's compiles which form its options asked for
(MW2_PPC_FORM_ASKED: 1, +2 AW_NX_STACK_UNMARKED, +4 AW_NX_PLAIN_MEMORY), and runtime/mmio_hook.h, which
is in front of every one of those files, refuses when the form its definitions make is another: a
library must not be the usual one and be taken for another (docs/guest-memory.md). This check has the
compiler read the header alone, in front of an empty file: every form asked for and given compiles,
and every way of not being given it stops with the header's own words (a compile that fails of
something else is not a refusal).

    python3 -B tests/guest_form_asked_test.py [compiler]      # default: $CXX, then c++
"""
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
HEADER = ROOT / "runtime" / "mmio_hook.h"
REFUSAL = "asked for one memory form"
SWITCH, SWITCH2 = "__SWITCH__", "__SWITCH2__"
STACK, PLAIN = "MW2_STACK_UNMARKED=1", "MW2_PLAIN_MEMORY=1"

# (what, the definitions, the form asked for or None, whether it is given)
CASES = [
    ("the Switch, as it was", [SWITCH], 1, True),
    ("the Switch, the stack's stores unmarked", [SWITCH, STACK], 3, True),
    ("the Switch, plain memory", [SWITCH, PLAIN], 5, True),
    ("the Switch, both", [SWITCH, STACK, PLAIN], 7, True),
    ("the Switch 2, both", [SWITCH, SWITCH2, STACK, PLAIN], 7, True),
    ("a PC, plain memory", [PLAIN], 5, True),
    ("the definitions without the question (CXXFLAGS)", [SWITCH, STACK, PLAIN], None, True),
    ("both asked for, the stack's alone given", [SWITCH, STACK], 7, False),
    ("both asked for, plain memory alone given", [SWITCH, PLAIN], 7, False),
    ("the stack's asked for, its definition lost", [SWITCH], 3, False),
    ("plain memory asked for, its definition lost", [SWITCH], 5, False),
    ("the stack's asked for where there is no watch (a PC)", [STACK], 3, False),
    ("the usual form asked for, another given", [SWITCH, STACK, PLAIN], 1, False),
]


def main():
    compiler = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("CXX", "c++")
    failures = []
    with tempfile.TemporaryDirectory() as folder:
        empty = pathlib.Path(folder) / "empty.cpp"
        empty.write_text("\n")
        for what, definitions, asked, given in CASES:
            command = [compiler, "-std=gnu++20", "-fsyntax-only"]
            command += ["-D" + definition for definition in definitions]
            if asked is not None:
                command.append(f"-DMW2_PPC_FORM_ASKED={asked}")
            command += ["-include", str(HEADER), str(empty)]
            done = subprocess.run(command, capture_output=True, text=True)
            refused = REFUSAL in done.stderr
            if given and done.returncode != 0:
                failures.append(f"{what}: does not compile: {done.stderr.strip()[:300]}")
            elif not given and done.returncode == 0:
                failures.append(f"{what}: compiles, and the library would not be the form asked for")
            elif not given and not refused:
                failures.append(f"{what}: stops, but not with the header's refusal: {done.stderr.strip()[:300]}")
    for failure in failures:
        print("FAIL " + failure)
    if failures:
        return 1
    stopped = sum(1 for case in CASES if not case[3])
    print(f"guest_form_asked_test: {len(CASES) - stopped} forms asked for and given compile, "
          f"{stopped} not given are refused by {HEADER.name} ({compiler})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
