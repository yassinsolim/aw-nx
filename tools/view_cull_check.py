#!/usr/bin/env python3
"""MW2_VIEW_CULL's arithmetic against the title's programs run another way, over a dumped frame.

    view_cull_check.py <draws.bin> <shader dir> <verdicts.tsv>

`verdicts.tsv` is what tools/view_cull_check.cpp printed for the same dump: for each draw whether its vertex program
can be culled by, the element the position is affine in, the position's rows for the draw, the rounding bound and
the verdict. Here every vertex of the draw's window (lowest to highest) is run through the program itself
(xenos_vertex_eval.py, 32-bit arithmetic as a chip's) and three things are asked:
  rows     the rows applied to the element give the program's x, y and w to within the bound, at every vertex
  safe     no draw is left out that has a vertex inside every plane (by the program's own numbers, no margin)
  reach    of the draws wholly beyond one plane by the program's numbers, how many (and how many triangles) are
           left out, and why the others are not
Exit code 1 when a row is outside its bound or a draw is wrongly left out.
"""
import collections
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import drawlist_report as dr                                     # noqa: E402
import xenos_vertex_eval as xe                                   # noqa: E402
from xenos_shader import load                                    # noqa: E402


def element_of(raw, first, lowest, highest, stride, offset, fmt, signed, integer):
    """The element of each vertex of the window as the cull decodes it: N x count float64."""
    count, widths, offsets, words, kind = xe.FORMATS[fmt]
    index = np.arange(lowest, highest + 1, dtype=np.int64)
    at = index * stride + offset - first
    out = np.zeros((len(index), count))
    for i in range(count):
        w = raw[at + words[i]].astype(np.uint32)
        if kind == "float":
            value = w.view(np.float32).astype(np.float64)
        elif kind == "half":
            value = ((w >> (16 * (i & 1))) & 0xFFFF).astype(np.uint16).view(np.float16).astype(np.float64)
        else:
            width = widths[i]
            field = (w >> offsets[i]) & ((1 << width) - 1 if width < 32 else 0xFFFFFFFF)
            value = field.astype(np.int64)
            if signed:
                value = np.where(field & (1 << (width - 1)), value - (1 << width), value)
            value = value.astype(np.float64)
            if not integer:
                value = value * float(np.float32(1.0 / ((1 << (width - 1)) - 1 if signed else (1 << width) - 1)))
        out[:, i] = value
    return out


def main():
    dump, shader_dir, verdicts = sys.argv[1:4]
    info, draws = dr.read(dump)
    rows = {}
    for line in open(verdicts):
        f = line.rstrip("\n").split("\t")
        rows[int(f[0])] = f
    programs = {}
    tally = collections.Counter()
    why = collections.Counter()
    worst = 0.0
    wrong = []
    for d in draws:
        f = rows[d.ordinal]
        state = f[2]
        triangles = len(dr.triangles_of(d))
        tally["draws"] += 1
        tally["triangles"] += triangles
        if d.vs not in programs:
            try:
                programs[d.vs] = xe.Program(load(os.path.join(shader_dir, "vertex_%016x.ucode" % d.vs)))
            except (OSError, xe.Unsupported) as e:
                programs[d.vs] = str(e)
        prog = programs[d.vs]
        transformed = (d.vte & 0x3F) == 0x3F
        if not isinstance(prog, xe.Program) or d.primitive not in (4, 5, 6) or not transformed or d.rectangles:
            if int(f[10]):
                wrong.append((d.ordinal, "left out, and not a draw the program could be run for"))
            continue
        window = np.arange(d.lowest, d.highest + 1, dtype=np.uint32)
        buffers = {slot: (xe.host_order(w["raw"], w["endian"]), w["first"]) for slot, w in d.fetch.items()}
        try:
            position, _ = prog.run(window, d.constants, d.booleans, buffers)
        except xe.Unsupported:
            position = None
        if position is None:
            if int(f[10]):
                wrong.append((d.ordinal, "left out, and the program could not be run"))
            continue
        clip = position.astype(np.float64)
        x, y, w = clip[:, 0], clip[:, 1], clip[:, 3]
        outside = bool((x < -w).all() or (x > w).all() or (y < -w).all() or (y > w).all() or (w < 0).all())
        tally["run draws"] += 1
        tally["run triangles"] += triangles
        if outside:
            tally["outside draws"] += 1
            tally["outside triangles"] += triangles
        culled = bool(int(f[10]))
        if culled:
            tally["left out draws"] += 1
            tally["left out triangles"] += triangles
            if not outside:
                wrong.append((d.ordinal, "left out with a vertex inside every plane"))
        elif outside:
            why[state if state != "ok" else "within the bound of a plane"] += triangles
        if state != "ok":
            continue
        slot, stride, offset, fmt, signed, integer, count = (int(v) for v in f[3:10])
        window_of = d.fetch[slot]
        element = element_of(xe.host_order(window_of["raw"], window_of["endian"]), window_of["first"], d.lowest,
                             d.highest, stride, offset, fmt, bool(signed), bool(integer))
        m = np.array([float(v) for v in f[12:32]]).reshape(4, 5)
        ones = np.concatenate([element, np.ones((len(element), 1))], axis=1)
        sizes = np.concatenate([np.abs(element), np.ones((len(element), 1))], axis=1)
        bound = sizes @ m[3, :count + 1]
        tally["rows checked"] += 1
        for k, got in enumerate((x, y, w)):
            error = np.abs(ones @ m[k, :count + 1] - got)
            share = float((error / np.maximum(bound, 1e-30)).max())
            worst = max(worst, share)
            if share > 1.0:
                wrong.append((d.ordinal, "row %d is %.3g of its bound off the program's number" % (k, share)))
    print("%s: frame %d: %d draws, %d triangles; %d draws (%d triangles) run on the PC"
          % (os.path.basename(dump), info["frame"], tally["draws"], tally["triangles"], tally["run draws"],
             tally["run triangles"]))
    print("  rows: %d draws' rows checked at every vertex of their windows; the worst is %.4f of its bound"
          % (tally["rows checked"], worst))
    print("  wholly beyond one plane by the program's numbers: %d draws, %d triangles; left out: %d draws, %d triangles"
          % (tally["outside draws"], tally["outside triangles"], tally["left out draws"], tally["left out triangles"]))
    for reason, triangles in why.most_common():
        print("  not left out though beyond: %d triangles: %s" % (triangles, reason))
    for ordinal, what in wrong[:20]:
        print("  WRONG: draw %d: %s" % (ordinal, what))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
