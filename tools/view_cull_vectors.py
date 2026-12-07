#!/usr/bin/env python3
"""Test vectors for MW2_VIEW_CULL's arithmetic (runtime/gpu/view_cull.cpp), made with the vertex programs' other
reading (tools/xenos_vertex_eval.py):

    python tools/view_cull_vectors.py > tests/data/view_cull.vectors

Programs are put together here, an instruction at a time, in the microcode's own encoding -- none is a title's --
in the shapes the titles' position code has (an element fetched, scaled and offset by constants, selected beside a
1 by a constant, taken through dot products with rows of constants, in one or two steps, with scalar steps, moves
and a block a boolean constant turns on), and in the shapes the cull has to refuse (a product of two fetched
values, an absolute value, a fraction, two elements, a predicate, relative addressing, a predicated block). Each is
run by the evaluator, in 32-bit arithmetic as a chip's, for vertices drawn at random, and the file holds the
program, its constants, the vertices as a console holds them and the position the evaluator gave each.
tests/view_cull_test.cpp reads it: the cull's rows have to give those positions to within its own bound, a run of
vertices the evaluator puts beyond one plane has to be left out, and a run with one vertex inside has to be kept;
`pair0` and `pair1` are one position code in two programs and have to come to the same key and the same rows.

The file is this script's output for its fixed seed: `python tools/view_cull_vectors.py | diff - tests/data/view_cull.vectors`.
"""
import struct
import sys

import numpy as np

import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xenos_vertex_eval as xe                                   # noqa: E402

RNG = np.random.default_rng(20261205)
COMP = {"x": 0, "y": 1, "z": 2, "w": 3}
VEC = dict(add=0, mul=1, max=2, min=3, frc=8, floor=10, mad=11, cndeq=12, cndge=13, dp4=15, dp3=16, dp2add=17)
SCA = dict(adds=0, muls=2, maxs=5, rcp=19, subs=25, setp_eq=27, sqrt=40, mulsc0=42, addsc0=44, subsc0=46,
           retain=50)
OPERANDS = {8: 1, 9: 1, 10: 1, 19: 1, 11: 3, 12: 3, 13: 3, 14: 3, 17: 3}


def swizzle(text):
    """Component-relative: each two-bit field is added to the place it sits in."""
    text = (text + text[-1] * 4)[:4]
    return sum(((COMP[ch] - c) & 3) << (2 * c) for c, ch in enumerate(text))


def mask(text):
    return sum(1 << COMP[ch] for ch in text)


class Src:
    def __init__(self, text):
        """"r3.xyzw", "-c12.wwww", "|r2|.xxxx"."""
        self.negate = text.startswith("-")
        text = text.lstrip("-")
        self.absolute = text.startswith("|")
        text = text.replace("|", "")
        name, _, comps = text.partition(".")
        self.temp = name[0] == "r"
        self.reg = int(name[1:])
        self.swizzle = swizzle(comps or "xyzw")


def alu(vector=None, scalar=None, export=False, predicated=False, relative=False):
    """vector: (op, "r5.xyz" or "o62.x", a, b, c); scalar: (op, "r5.w", source)."""
    w0 = w1 = w2 = 0
    sources = [None, None, None]
    absolute = False
    if vector:
        op, dest, *operands = vector
        name, _, comps = dest.partition(".")
        w0 |= int(name[1:]) | mask(comps) << 16
        w2 |= VEC[op] << 24
        for i, text in enumerate(operands):
            sources[i] = Src(text)
    if scalar:
        op, dest, text = scalar
        name, _, comps = dest.partition(".")
        if not vector:
            w0 |= int(name[1:])
        w0 |= int(name[1:]) << 8 | mask(comps) << 20 | SCA[op] << 26
        sources[2] = Src(text)
    else:
        w0 |= SCA["retain"] << 26
    if export:
        w0 |= 1 << 15
    for i, s in enumerate(sources):
        if s is None:
            continue
        shift = (16, 8, 0)[i]
        reg = s.reg | (0x80 if (s.temp and s.absolute) else 0)
        w1 |= s.swizzle << shift | int(s.negate) << (26, 25, 24)[i]
        w2 |= reg << shift | int(s.temp) << (31, 30, 29)[i]
        absolute = absolute or (s.absolute and not s.temp)
    if absolute:
        w0 |= 1 << 7
    if predicated:
        w1 |= 1 << 28
    if relative:
        w1 |= 1 << 31
    return ("alu", (w0, w1, w2))


def fetch(dest, slot, stride, offset, fmt, signed=True, integer=True, mini=False, exponent=0, predicated=False):
    """dest: "r1.xyz1": for each of the register's components, which the element gives, 0, 1 or _ (left)."""
    name, _, comps = dest.partition(".")
    select = {"x": 0, "y": 1, "z": 2, "w": 3, "0": 4, "1": 5, "_": 7}
    w0 = 0 | 0 << 5 | int(name[1:]) << 12 | 1 << 19 | (slot // 3) << 20 | (slot % 3) << 25
    w1 = sum(select[ch] << (3 * c) for c, ch in enumerate(comps)) | int(signed) << 12 | int(integer) << 13 | \
        fmt << 16 | (exponent & 0x3F) << 24 | int(mini) << 30 | int(predicated) << 31
    w2 = stride | (offset & 0x7FFFFF) << 8
    return ("fetch", (w0, w1, w2))


def program(blocks):
    """blocks: lists of instructions, or (boolean, wanted, [instructions]) or ("predicate", [..])."""
    flow = []
    count = len(blocks) + (len(blocks) & 1)         # control flow comes in pairs; the last is an end
    address = count // 2
    body = []
    for i, block in enumerate(blocks):
        opcode, boolean, wanted, instructions = 1, 0, 0, block
        if isinstance(block, tuple) and block[0] == "predicate":
            opcode, instructions = 5, block[1]
        elif isinstance(block, tuple):
            opcode, boolean, wanted, instructions = 3, block[0], int(block[1]), block[2]
        if i == len(blocks) - 1:
            opcode += 1                                 # the end's form of the same
        sequence = sum(1 << (2 * n) for n, (kind, _) in enumerate(instructions) if kind == "fetch")
        word0 = address | len(instructions) << 12 | sequence << 16
        word1 = opcode << 12 | boolean << 2 | wanted << 10
        flow.append((word0, word1))
        address += len(instructions)
        body.extend(words for _, words in instructions)
    while len(flow) < count:
        flow.insert(len(flow) - 1, (0, 0))              # a nop before the end
    out = []
    for i in range(0, count, 2):
        (a0, a1), (b0, b1) = flow[i], flow[i + 1]
        out += [a0 & 0xFFFFFFFF, (a1 & 0xFFFF) | (b0 & 0xFFFF) << 16, (b0 >> 16) | (b1 & 0xFFFF) << 16]
    for words in body:
        out += list(words)
    return out


# ---- the element as a console holds it ----
def encode(fmt, signed, integer, values):
    """Host dwords of one element from its components (numbers the format can hold)."""
    count, widths, offsets, words, kind = xe.FORMATS[fmt]
    dwords = [0] * (max(words[:count]) + 1)
    for i in range(count):
        if kind == "float":
            dwords[words[i]] = struct.unpack("<I", struct.pack("<f", values[i]))[0]
        elif kind == "half":
            dwords[words[i]] |= int(np.float16(values[i]).view(np.uint16)) << (16 * (i & 1))
        else:
            dwords[words[i]] |= (int(values[i]) & ((1 << widths[i]) - 1)) << offsets[i]
    return dwords


def guest_bytes(dwords, endian):
    out = b""
    for d in dwords:
        if endian == 1:
            d = ((d & 0x00FF00FF) << 8) | ((d >> 8) & 0x00FF00FF)
        elif endian == 2:
            d = struct.unpack(">I", struct.pack("<I", d))[0]
        elif endian == 3:
            d = (d >> 16) | ((d << 16) & 0xFFFFFFFF)
        out += struct.pack("<I", d)
    return out


def random_values(fmt, signed, integer, whole=False):
    count, widths, offsets, words, kind = xe.FORMATS[fmt]
    if kind in ("float", "half"):
        values = [float(np.float32(v)) for v in RNG.uniform(-600.0, 600.0, count)]
        if whole and count == 4:
            # A position taken with its own fourth component: near 1, as a title's is. Hundreds there would
            # multiply a placement of 90,000 units into sums no bound of a few units could hold.
            values[3] = float(np.float32(RNG.uniform(0.5, 2.0)))
        return values
    return [int(RNG.integers(-(1 << (w - 1)), 1 << (w - 1))) if signed else int(RNG.integers(0, 1 << w))
            for w in widths[:count]]


def camera():
    """Rows of constants a title's position code uses: the element's scale and offset, a placement far from the
    world's origin, and a view and projection that looks at where the placement puts things."""
    def rotation():
        q = RNG.normal(size=4)
        q /= np.linalg.norm(q)
        a, b, c, d = q
        return np.array([[a*a+b*b-c*c-d*d, 2*(b*c-a*d), 2*(b*d+a*c)], [2*(b*c+a*d), a*a-b*b+c*c-d*d, 2*(c*d-a*b)],
                         [2*(b*d-a*c), 2*(c*d+a*b), a*a-b*b-c*c+d*d]])
    place = np.eye(4)
    place[:3, :3] = rotation()
    place[:3, 3] = RNG.uniform(-90000.0, 90000.0, 3)
    view = np.eye(4)
    view[:3, :3] = rotation()
    eye = place[:3, 3] + RNG.uniform(-300.0, 300.0, 3)
    view[:3, 3] = -view[:3, :3] @ eye
    near, far, half = 4.0, 8000.0, RNG.uniform(0.5, 1.2)
    projection = np.array([[1.0 / half, 0, 0, 0], [0, 1.6 / half, 0, 0], [0, 0, far / (far - near), -near * far / (far - near)],
                           [0, 0, 1, 0]])
    return place, projection @ view


def case(name, blocks, element=None, endian=2, constants=None, booleans=0, refused=False, vertices=48, whole=False):
    """element: (slot, stride, offset, fmt, signed, integer) the position is expected to be affine in."""
    words = program(blocks)
    c = np.zeros((256, 4), np.float32)
    for index, row in (constants or {}).items():
        c[index] = row
    print("case %s %s" % (name, "refused" if refused else "usable"))
    print("words %d %s" % (len(words), " ".join("%08X" % w for w in words)))
    used = [i for i in range(256) if c[i].any()]
    print("constants %d" % len(used))
    for i in used:
        print("c %d %s" % (i, " ".join("%.9g" % v for v in c[i])))
    print("booleans %08X" % booleans)
    if refused:
        print("end")
        return
    slot, stride, offset, fmt, signed, integer = element
    count = xe.FORMATS[fmt][0]
    print("element %d %d %d %d %d %d %d" % (slot, stride, offset, fmt, int(signed), int(integer), count))
    # The buffers: the element's, and one for every other constant the program fetches through, of random bits.
    rows, host = [], []
    for _ in range(vertices):
        dwords = [int(v) for v in RNG.integers(0, 1 << 32, stride)]
        own = encode(fmt, signed, integer, random_values(fmt, signed, integer, whole))
        dwords[offset:offset + len(own)] = own
        host.append(dwords)
        rows.append(guest_bytes(dwords, endian))
    buffers = {s: (np.array(RNG.integers(0, 1 << 32, vertices * 8), np.uint32), 0) for s in range(96)}
    buffers[slot] = (np.array(host, np.uint32).reshape(-1), 0)
    booleans8 = np.zeros(8, np.uint32)
    booleans8[0] = booleans
    position, _ = xe.Program(words).run(np.arange(vertices, dtype=np.uint32), c, booleans8, buffers)
    print("vertices %d %d %d" % (vertices, stride, endian))
    for v in range(vertices):
        print("v %s %.9g %.9g %.9g" % (rows[v].hex(), position[v, 0], position[v, 1], position[v, 3]))
    print("end")


def rows_of(matrix, first):
    return {first + i: matrix[i] for i in range(4)}


def position_by(source, first, out="o62"):
    """The position's four components, each a dot product of `source` with a row of constants."""
    return [alu(vector=("dp4", "%s.%s" % (out, "xyzw"[i]), source, "c%d.xyzw" % (first + i)), export=out[0] == "o")
            for i in range(4)]


def main():
    print("# tools/view_cull_vectors.py's output: programs of no title, the positions tools/xenos_vertex_eval.py gives.")
    # 1 to 8: the titles' shapes over formats and byte orders.
    shapes = [(26, True, True, 5, 0, 1, "r1.xyz1"), (57, True, True, 7, 0, 2, "r1.xyz1"), (38, True, True, 6, 0, 2, "r1.xyz1"),
              (26, True, True, 5, 0, 1, "r1.yxw1"), (57, True, True, 12, 3, 2, "r1.xyz1"), (38, True, True, 12, 4, 0, "r1.xyzw"),
              (32, True, True, 4, 1, 2, "r1.xyz1"), (7, True, False, 3, 1, 2, "r1.xyz1"), (26, False, False, 5, 2, 3, "r1.xyz1"),
              (37, True, True, 4, 0, 2, "r1.xy01")]
    for n, (fmt, signed, integer, stride, offset, endian, dest) in enumerate(shapes):
        place, clip = camera()
        scale = np.array([RNG.uniform(0.002, 0.05)] * 3 + [1.0]) if xe.FORMATS[fmt][4] == "packed" and integer else np.ones(4)
        if xe.FORMATS[fmt][4] == "packed" and not integer:
            scale = np.array([400.0, 400.0, 400.0, 1.0])
        constants = {20: scale, 21: [3.0, -7.0, 11.0, 0.0]}
        constants.update(rows_of(place, 4))
        constants.update(rows_of(clip, 0))
        blocks = [[fetch(dest, 95, stride, offset, fmt, signed, integer)],
                  [alu(vector=("mad", "r2.xyzw", "r1.xyzw", "c20.xyzw", "c21.xyzw"))] + position_by("r2.xyzw", 4, "r5"),
                  position_by("r5.xyzw", 0)]
        case("shape%d" % n, blocks, (95, stride, offset, fmt, signed, integer), endian, constants, whole=dest.endswith("w"))

    # The select beside a 1, swizzled sources and rows, as Advanced Warfare's programs have it.
    place, clip = camera()
    constants = {255: [0.0, 1.0, 0.0, 0.0]}
    constants.update(rows_of(place[:, [2, 0, 1, 3]], 4))
    constants.update(rows_of(clip[:, [3, 2, 0, 1]], 0))
    blocks = [[fetch("r1.yxwz", 95, 5, 0, 26)],
              [alu(vector=("cndeq", "r4.xyzw", "c255.xxxy", "r1.zxyy", "c255.yyyy"))] +
              [alu(vector=("dp4", "r5.%s" % "xyzw"[i], "c%d.zxyw" % (4 + i), "r4.xyzw")) for i in range(4)],
              [alu(vector=("dp4", "o62.%s" % "xyzw"[i], "r5.wzxy", "c%d.wzxy" % i), export=True) for i in range(4)]]
    case("select", blocks, (95, 5, 0, 26, True, True), 1, constants)

    # A second stream, mini fetches of other elements, and arithmetic the position never hears of.
    place, clip = camera()
    constants = rows_of(clip @ place, 0)
    constants[30] = [1.0, 0.0, 0.0, 1.0]
    blocks = [[fetch("r3.__yx", 94, 5, 4, 31), fetch("r1.xyzw", 95, 6, 0, 38), fetch("r6._xyz", 95, 6, 4, 7, True, False, mini=True),
               fetch("r7.xyz_", 95, 6, 5, 7, True, False, mini=True)],
              [alu(vector=("cndeq", "r4.xyzw", "c30.yyyx", "r1.xyzz", "c30.xxxx")),
               alu(vector=("mul", "r8.xyzw", "r6.xyzw", "r7.xyzw")), alu(vector=("frc", "r9.xyzw", "r8.xyzw")),
               alu(vector=("dp3", "r8.x", "r6.xyzz", "r6.xyzz"), scalar=("sqrt", "r8.y", "|r8|.xxxx")),
               alu(vector=("max", "o3.xyzw", "r9.xyzw", "r9.xyzw"), export=True)],
              position_by("r4.xyzw", 0)]
    case("streams", blocks, (95, 6, 0, 38, True, True), 2, constants)

    # The same position code in two programs (a pass's depth-alone program and its colour one): the second fetches
    # another element and has arithmetic of its own, with constants of its own, that the position never hears of.
    place, clip = camera()
    constants = rows_of(clip, 0)
    constants.update(rows_of(place, 4))
    placed, clipped = position_by("r1.xyzw", 4, "r5"), position_by("r5.xyzw", 0)     # a block holds six at most
    case("pair0", [[fetch("r1.xyz1", 95, 6, 0, 57)], placed, clipped], (95, 6, 0, 57, True, True), 2, constants)
    constants[60] = [0.5, 0.25, 2.0, 1.0]
    constants[61] = [0.1, 0.2, 0.3, 0.4]
    case("pair1", [[fetch("r1.xyz1", 95, 6, 0, 57), fetch("r2.xyzw", 95, 6, 3, 6, False, False, mini=True)], placed,
                   clipped + [alu(vector=("mul", "r8.xyzw", "r2.xyzw", "c60.xyzw")),
                              alu(vector=("max", "o3.xyzw", "r8.xyzw", "c61.xyzw"), export=True)]],
         (95, 6, 0, 57, True, True), 2, constants)

    # The position in an element read at the address of a fetch in the block before it, of which nothing else is
    # needed.
    place, clip = camera()
    constants = rows_of(clip @ place, 0)
    case("address", [[fetch("r2.xyzw", 95, 6, 3, 6, False, False)],
                     [fetch("r1.xyz1", 95, 6, 0, 57, mini=True)] + position_by("r1.xyzw", 0)],
         (95, 6, 0, 57, True, True), 2, constants)

    # Scalar steps: a component made by a product with a constant and a sum, and a constant's reciprocal.
    place, clip = camera()
    constants = rows_of(clip @ place, 0)
    constants[40] = [0.25, 8.0, -3.0, 2.0]
    blocks = [[fetch("r1.xyz1", 95, 3, 0, 57)],
              [alu(scalar=("rcp", "r6.x", "c40.xyzw")),
               alu(vector=("mul", "r2.xyzw", "r1.xyzw", "c40.yyyy"), scalar=("mulsc0", "r3.x", "c40.xxxx")),
               alu(vector=("add", "r2.xyz", "r2.xyzw", "-c40.zzzz"))] + position_by("r2.xyzw", 0)]
    case("scalars", blocks, (95, 3, 0, 57, True, True), 2, constants)

    # A block a boolean constant turns on, both ways.
    for wanted, booleans in ((1, 1 << 5), (1, 0), (0, 0)):
        place, clip = camera()
        constants = rows_of(clip @ place, 0)
        constants[50] = [120.0, -40.0, 15.0, 0.0]
        blocks = [[fetch("r1.xyz1", 95, 4, 0, 57)],
                  (5, wanted, [alu(vector=("add", "r1.xyz", "r1.xyzw", "c50.xyzw"))]),
                  position_by("r1.xyzw", 0)]
        case("block%d%d" % (wanted, int(booleans != 0)), blocks, (95, 4, 0, 57, True, True), 2, constants, booleans)

    # What has to be refused.
    place, clip = camera()
    constants = rows_of(clip @ place, 0)
    head = [fetch("r1.xyz1", 95, 6, 0, 57), fetch("r2.xyzw", 95, 6, 3, 6, False, False, mini=True)]
    tail = position_by("r3.xyzw", 0)
    refusals = {
        "product": [alu(vector=("mul", "r3.xyzw", "r1.xyzw", "r1.wxyz"))],
        "absolute": [alu(vector=("add", "r3.xyzw", "|r1|.xyzw", "c50.xyzw"))],
        "fraction": [alu(vector=("frc", "r3.xyzw", "r1.xyzw"))],
        "two": [alu(vector=("mul", "r3.xyzw", "r1.xyzw", "r2.xxxx"))],
        "weights": [alu(vector=("mad", "r3.xyzw", "r1.xyzw", "r2.xxxx", "r1.xyzw"))],
        "largest": [alu(vector=("max", "r3.xyzw", "r1.xyzw", "c50.xyzw"))],
        "predicated": [alu(vector=("add", "r3.xyzw", "r1.xyzw", "c50.xyzw"), predicated=True)],
        "predicate": [alu(vector=("add", "r3.xyzw", "r1.xyzw", "c50.xyzw"), scalar=("setp_eq", "r4.x", "r1.xxxx"))],
        "relative": [alu(vector=("add", "r3.xyzw", "r1.xyzw", "c50.xyzw"), relative=True)],
        "chosen": [alu(vector=("cndge", "r3.xyzw", "r1.xxxx", "r1.xyzw", "c50.xyzw"))],
        "root": [alu(vector=("add", "r3.xyzw", "r1.xyzw", "c50.xyzw"), scalar=("sqrt", "r3.x", "r1.xxxx"))],
    }
    for name, middle in refusals.items():
        case(name, [head, middle + tail], constants=constants, refused=True)
    case("block", [head, ("predicate", [alu(vector=("add", "r3.xyzw", "r1.xyzw", "c50.xyzw"))]), tail],
         constants=constants, refused=True)
    case("nothing", [[alu(vector=("add", "r3.xyzw", "c1.xyzw", "c50.xyzw"))] + tail], constants=constants, refused=True)


if __name__ == "__main__":
    main()
