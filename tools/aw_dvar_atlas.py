#!/usr/bin/env python3
"""How Advanced Warfare's three executables register the dvars the graphics levels name.

    python tools/aw_dvar_atlas.py --names tests/data/aw_preset_dvars.names \\
        --campaign <ppc_aw> <default.pe> --disc <ppc_aw_mp> <default_mp.pe> \\
        --update <ppc_aw_mp_tu17> <default_mp.pe>  > tests/data/aw_preset_dvars.tsv

For each name, in each executable: whether the title registers it (its name is in the image and a registration
names it), and what the registration says: the type, the flag word, the default and the domain. Read from the
recompiled sources (`ppc_*`, made by setup/setup.sh) and the decrypted image (`default.pe`, `xexdump.py`), both of
which are the player's own and stay where they are: only these facts are written.

tests/graphics_preset_test.cpp reads the output to hold runtime/graphics_preset.h to the executables: every dvar the
levels write exists, has the type the table says, carries the cheat flag where the table says so, and is asked for
nothing outside its domain and nothing better than its default.

How the registrations are read. The multiplayer's executables have one routine, `(name r3, type r4, flags r5,
default r6:r7, domain r8)`, the 16-byte default and the two-word domain being built on the stack and loaded into
those registers. The campaign has typed routines (bool: value r4, flags r5; int: value r4, min r5, max r6, flags
r7; float: value f1, min f2, max f3, flags r7) over a generic one of the same shape. A site is found by the name's
address (the `lis`/`addi` pair that loads it into r3); its arguments are the registers and stack the
instructions before it leave, run in order over a small register file, with `lfs` reading the image's constants.

Not a general decompiler: a register that was not set by a literal is "?", and the atlas says so.
"""
import argparse
import glob
import os
import re
import struct
import sys

BASE = 0x82000000
KINDS = {0: "bool", 1: "float", 2: "vec2", 3: "vec3", 4: "vec4", 5: "int", 7: "string", 9: "color"}
# The generic register routine of each executable (graphics_preset.cpp hooks the same).
GENERIC = {"campaign": "sub_8249FA18", "disc": "sub_823846C8", "update": "sub_82366E48"}
TYPED = {"sub_8249FAA0": "bool", "sub_8249FAE8": "int", "sub_8249FB28": "float"}
VOLATILE_R = ["r%d" % n for n in range(0, 13)]
VOLATILE_F = ["f%d" % n for n in range(0, 14)]


class State:
    def __init__(self):
        self.r, self.f, self.stack, self.ptr = {}, {}, {}, {}

    def put(self, off, data):
        for i, b in enumerate(data):
            self.stack[off + i] = b

    def get(self, off, n):
        if any((off + i) not in self.stack for i in range(n)):
            return None
        return bytes(self.stack[off + i] for i in range(n))


class Image:
    def __init__(self, path):
        self.data = open(path, "rb").read()

    def find(self, name):
        # The string is whole (a NUL after it) and starts where no name character precedes it: the compiler may
        # have pooled it after a byte that is not a NUL, so the byte before is only required not to be printable.
        found = re.search(rb"(?<![\x20-\x7e])" + re.escape(name.encode()) + rb"\0", self.data)
        return BASE + found.start() if found else None

    def f32(self, va):
        o = va - BASE
        return struct.unpack(">f", self.data[o:o + 4])[0]


def step(ins, st, image):
    """One instruction over the register file."""
    m = re.match(r"li (r\d+),(-?\d+)$", ins)
    if m:
        st.r[m.group(1)] = int(m.group(2)) & 0xFFFFFFFFFFFFFFFF
        st.ptr.pop(m.group(1), None)
        return
    m = re.match(r"lis (r\d+),(-?\d+)$", ins)
    if m:
        st.r[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
        st.ptr.pop(m.group(1), None)
        return
    m = re.match(r"addi (r\d+),(r\d+),(-?\d+)$", ins)
    if m:
        d, a, imm = m.group(1), m.group(2), int(m.group(3))
        if a == "r1":
            st.ptr[d] = ("r1", imm)
            st.r.pop(d, None)
        elif a in st.r:
            st.r[d] = (st.r[a] + imm) & 0xFFFFFFFF
            st.ptr.pop(d, None)
        else:
            st.r.pop(d, None)
            st.ptr.pop(d, None)
        return
    m = re.match(r"ori (r\d+),(r\d+),(\d+)$", ins)
    if m:
        d, a, imm = m.group(1), m.group(2), int(m.group(3))
        if a in st.r:
            st.r[d] = st.r[a] | imm
        else:
            st.r.pop(d, None)
        st.ptr.pop(d, None)
        return
    m = re.match(r"mr (r\d+),(r\d+)$", ins)
    if m:
        d, a = m.group(1), m.group(2)
        (st.r.__setitem__(d, st.r[a]) if a in st.r else st.r.pop(d, None))
        (st.ptr.__setitem__(d, st.ptr[a]) if a in st.ptr else st.ptr.pop(d, None))
        return
    m = re.match(r"lfs (f\d+),(-?\d+)\((r\d+)\)$", ins)
    if m:
        d, off, a = m.group(1), int(m.group(2)), m.group(3)
        try:
            st.f[d] = image.f32(st.r[a] + off)
        except (KeyError, struct.error):
            st.f.pop(d, None)
        return
    m = re.match(r"(stw|stb|stfs|std|sth) ((?:r|f)\d+),(-?\d+)\((r\d+)\)$", ins)
    if m:
        op, s, off, b = m.group(1), m.group(2), int(m.group(3)), m.group(4)
        if b == "r1":
            at = off
        elif b in st.ptr and st.ptr[b][0] == "r1":
            at = st.ptr[b][1] + off
        else:
            return
        size = {"stw": 4, "stb": 1, "stfs": 4, "std": 8, "sth": 2}[op]
        if op == "stfs":
            data = struct.pack(">f", st.f[s]) if s in st.f else None
        else:
            data = (st.r[s] & ((1 << (8 * size)) - 1)).to_bytes(size, "big") if s in st.r else None
        if data is None:
            for i in range(size):
                st.stack.pop(at + i, None)
        else:
            st.put(at, data)
        return
    m = re.match(r"(ld|lwz) (r\d+),(-?\d+)\(r1\)$", ins)
    if m:
        size = 8 if m.group(1) == "ld" else 4
        data = st.get(int(m.group(3)), size)
        if data is None:
            st.r.pop(m.group(2), None)
        else:
            st.r[m.group(2)] = int.from_bytes(data, "big")
        st.ptr.pop(m.group(2), None)
        return
    m = re.match(r"(?:fmr|fmuls|fadds|fsubs|fdivs) (f\d+),", ins)
    if m:
        st.f.pop(m.group(1), None)
        return
    m = re.match(r"[a-z.]+ (r\d+),", ins)
    if m and not ins.startswith(("st", "cmp", "b", "mtlr", "mtctr")):
        st.r.pop(m.group(1), None)
        st.ptr.pop(m.group(1), None)


def word(data, kind):
    if data is None:
        return None
    return struct.unpack(">f" if kind == "float" else ">i", data)[0]


def signed(x):
    return struct.unpack(">i", (x & 0xFFFFFFFF).to_bytes(4, "big"))[0] if x is not None else None


def read_tree(tree, image, title, wanted):
    """name -> list of (kind, flags, default, min, max) in the order of the sites."""
    addresses = {n: image.find(n) for n in wanted}
    by_address = {a: n for n, a in addresses.items() if a}
    found = {}
    files = sorted(glob.glob(os.path.join(tree, "ppc_recomp.*.cpp")), key=lambda p: int(p.split(".")[-2]))
    for path in files:
        st, last6, last8 = State(), None, None
        for line in open(path, encoding="utf-8", errors="replace"):
            s = line.strip()
            if s.startswith("PPC_FUNC_IMPL("):
                st, last6, last8 = State(), None, None
                continue
            if s.startswith("// "):
                ins = s[3:]
                m = re.match(r"ld r6,(-?\d+)\(r1\)$", ins)
                last6 = int(m.group(1)) if m else last6
                m = re.match(r"ld r8,(-?\d+)\(r1\)$", ins)
                last8 = int(m.group(1)) if m else last8
                step(ins, st, image)
                continue
            m = re.match(r"(sub_[0-9A-F]+)\(ctx, base\);", s)
            if not m:
                continue
            callee = m.group(1)
            name = by_address.get(st.r.get("r3"))
            if name:
                row = None
                if callee == GENERIC[title] and title != "campaign":
                    typ = st.r.get("r4")
                    kind = KINDS.get(typ, str(typ))
                    at = last6 if last6 is not None else 112
                    dv = mn = mx = None
                    if typ == 0:
                        d = st.get(at, 1)
                        dv = d[0] if d else None
                    elif typ in (1, 5):
                        dv = word(st.get(at, 4), kind)
                        if last8 is not None:
                            mn = word(st.get(last8, 4), kind)
                            mx = word(st.get(last8 + 4, 4), kind)
                    row = (kind, st.r.get("r5"), dv, mn, mx)
                elif title == "campaign" and callee in TYPED:
                    kind = TYPED[callee]
                    if kind == "bool":
                        v = st.r.get("r4")
                        row = (kind, st.r.get("r5"), (v & 0xFF) if v is not None else None, None, None)
                    elif kind == "int":
                        row = (kind, st.r.get("r7"), signed(st.r.get("r4")), signed(st.r.get("r5")),
                               signed(st.r.get("r6")))
                    else:
                        row = (kind, st.r.get("r7"), st.f.get("f1"), st.f.get("f2"), st.f.get("f3"))
                elif title == "campaign" and callee == GENERIC["campaign"]:
                    typ = st.r.get("r4")
                    row = (KINDS.get(typ, str(typ)), st.r.get("r5"), None, None, None)
                if row:
                    found.setdefault(name, []).append(row)
            for reg in VOLATILE_R:
                st.r.pop(reg, None)
                st.ptr.pop(reg, None)
            for reg in VOLATILE_F:
                st.f.pop(reg, None)
    return addresses, found


def fmt(x):
    if x is None:
        return "?"
    if isinstance(x, float):
        return "%g" % x
    return str(x)


def cell(address, rows):
    if not address:
        return "absent"
    if not rows:
        return "unread"
    # a dvar registered twice keeps the first registration's words that agree
    kind, flags, dv, mn, mx = rows[0]
    for other in rows[1:]:
        flags = flags if other[1] == flags else None
        dv = dv if other[2] == dv else None
    return ":".join([kind, "?" if flags is None else "0x%X" % flags, fmt(dv), fmt(mn), fmt(mx)])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--names", required=True, help="a file of dvar names, one a line (# comments)")
    for title in ("campaign", "disc", "update"):
        ap.add_argument("--" + title, nargs=2, metavar=("PPC_TREE", "IMAGE"), required=True)
    args = ap.parse_args()
    names = [l.split("#")[0].strip() for l in open(args.names) if l.split("#")[0].strip()]
    out = {}
    for title in ("campaign", "disc", "update"):
        tree, image_path = getattr(args, title)
        out[title] = read_tree(tree, Image(image_path), title, names)
    print("# How Advanced Warfare registers each dvar graphics_preset.h names: tools/aw_dvar_atlas.py, read from the")
    print("# recompiled sources and decrypted images of the three executables. absent: the name is not in the image;")
    print("# unread: it is, and no registration was decoded; otherwise kind:flags:default:min:max, ? where the")
    print("# registration does not give it as a literal.")
    print("# dvar\tcampaign\tdisc\tupdate")
    for name in names:
        cells = [cell(*(out[t][0].get(name), out[t][1].get(name))) for t in ("campaign", "disc", "update")]
        print("\t".join([name] + cells))


if __name__ == "__main__":
    sys.exit(main())
