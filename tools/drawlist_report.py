#!/usr/bin/env python3
"""What a frame is made of, from MW2_DUMP_DRAWS's file and the programs MW2_DUMP_SHADERS wrote.

    drawlist_report.py <draws.bin> <shader dir> [--tsv <file>] [--cache <entries>] [--all-targets]

Per draw: the two programs, the primitive, indices and how they are held, the vertices the indices name
(distinct, and the window from the lowest to the highest), each vertex buffer's stride and the elements the vertex
program declares on it. Then, with the vertex program run on the PC for every distinct vertex
(xenos_vertex_eval.py), each triangle of the scene's pass as the chip's fixed stages would take it: outside the
view (all three corners beyond one plane), facing away under the draw's culling, of no area, and of the rest how
many are smaller than a pixel of the scene as it is drawn (the header's size: 594x348 at 58 %) and how many cover
no pixel centre at all. Tables by vertex program; --tsv writes the draw list.
"""
import collections
import os
import struct
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from xenos_shader import load                                      # noqa: E402
from xenos_vertex_eval import FORMAT_NAMES, Program, Unsupported, host_order   # noqa: E402

PRIMITIVES = {1: "point list", 2: "line list", 3: "line strip", 4: "triangle list", 5: "triangle fan",
              6: "triangle strip", 8: "rectangle list", 13: "quad list"}
HEAD = ("primitive indexCount indexed index32 lowest highest depthOnly rectangles joins surface colour depth mode "
        "depthControl colourMask modeCntl colourControl programCntl vte blend scissorTL scissorBR "
        "vx vxo vy vyo vz vzo wroteConstants wroteVertices wroteIndices reusedVertices indexAddress").split()


class Draw:
    pass


def read(path):
    data = open(path, "rb").read()
    if data[:4] != b"AWDL":
        raise SystemExit(path + ": not a draw dump")
    version, frame, drawn_w, drawn_h, pitch, _ = struct.unpack_from("<IQIIII", data, 4)
    at = 32
    draws = []
    world = None
    while at < len(data):
        (ordinal,) = struct.unpack_from("<I", data, at)
        at += 4
        if ordinal == 0xFFFFFFFF:
            (world,) = struct.unpack_from("<I", data, at)
            break
        d = Draw()
        d.ordinal = ordinal
        d.vs, d.ps, count = struct.unpack_from("<QQI", data, at)
        at += 20
        head = struct.unpack_from("<%dI" % count, data, at)
        at += 4 * count
        for name, value in zip(HEAD, head):
            setattr(d, name, value)
        d.viewport = struct.unpack("<6f", struct.pack("<6I", d.vx, d.vxo, d.vy, d.vyo, d.vz, d.vzo))
        (d.base,) = struct.unpack_from("<I", data, at)
        at += 4
        d.constants = np.frombuffer(data, "<f4", 1024, at).reshape(256, 4)
        at += 4096
        d.booleans = np.frombuffer(data, "<u4", 8, at)
        at += 32 + 128
        (fetches,) = struct.unpack_from("<I", data, at)
        at += 4
        d.fetch = {}
        for _ in range(fetches):
            pair, physical, endian, declared, stride, tail, first, dwords = struct.unpack_from("<8I", data, at)
            at += 32
            raw = np.frombuffer(data, "<u4", dwords, at)
            at += dwords * 4
            d.fetch[pair] = dict(physical=physical, endian=endian, declared=declared, stride=stride, tail=tail,
                                 first=first, raw=raw)
        (index_bytes,) = struct.unpack_from("<I", data, at)
        at += 4
        if index_bytes:
            d.indices = np.frombuffer(data, ">u4" if d.index32 else ">u2", index_bytes // (4 if d.index32 else 2),
                                      at).astype(np.uint32)
        else:
            d.indices = None
        at += index_bytes
        draws.append(d)
    return dict(frame=frame, drawn=(drawn_w, drawn_h), pitch=pitch, world=world), draws


def triangles_of(d):
    """The draw's triangles as rows of three positions in its vertex order (the title's indices)."""
    if d.indices is not None:
        order = d.indices
    else:
        order = np.arange(d.indexCount, dtype=np.uint32)
    p = d.primitive
    if p == 4:
        n = len(order) // 3
        return order[:n * 3].reshape(n, 3)
    if p == 8:      # a rectangle: a b c, and a c d with the corner the renderer makes; counted as two of a b c
        n = len(order) // 3
        tri = order[:n * 3].reshape(n, 3)
        return np.concatenate([tri, tri])
    if p == 6:
        n = max(len(order) - 2, 0)
        tri = np.stack([order[:n], order[1:n + 1], order[2:n + 2]], axis=1)
        tri[1::2] = tri[1::2][:, [1, 0, 2]]
        return tri
    if p == 5:
        n = max(len(order) - 2, 0)
        return np.stack([np.repeat(order[:1], n), order[1:n + 1], order[2:n + 2]], axis=1)
    return np.zeros((0, 3), np.uint32)


def cache_misses(order, entries):
    """Vertices shaded with a first-in first-out cache of `entries` transformed vertices, as a chip keeps."""
    from collections import deque
    held = set()
    queue = deque()
    misses = 0
    for index in order.tolist():
        if index in held:
            continue
        misses += 1
        held.add(index)
        queue.append(index)
        if len(queue) > entries:
            held.discard(queue.popleft())
    return misses


def main():
    args = sys.argv[1:]
    tsv = cache_entries = None
    every_target = False
    names = []
    while args:
        a = args.pop(0)
        if a == "--tsv":
            tsv = args.pop(0)
        elif a == "--cache":
            cache_entries = int(args.pop(0))
        elif a == "--all-targets":
            every_target = True
        else:
            names.append(a)
    dump, shader_dir = names[:2]
    info, draws = read(dump)
    programs = {}

    def program(vs):
        if vs not in programs:
            path = os.path.join(shader_dir, "vertex_%016x.ucode" % vs)
            try:
                programs[vs] = Program(load(path))
            except (OSError, Unsupported) as e:
                programs[vs] = str(e)
        return programs[vs]

    # The scene's surface: the one most triangles go to.
    by_target = collections.Counter()
    for d in draws:
        d.target = (d.surface & 0x3FFF, 1 << ((d.surface >> 16) & 3), d.colour & 0xFFF)
        d.tris = triangles_of(d)
        by_target[d.target] += len(d.tris)
    scene = by_target.most_common(1)[0][0]
    drawn_w, drawn_h = info["drawn"]
    print("frame %d: %d draws, %d triangles; the world %s; the scene's surface: pitch %d %dx tile %d, drawn %dx%d"
          % (info["frame"], len(draws), sum(len(d.tris) for d in draws),
             "drawn" if info["world"] else "not drawn", scene[0], scene[1], scene[2], drawn_w, drawn_h))
    print("by surface (pitch, samples, tile): " + "; ".join(
        "%d %dx tile %d: %d draws, %d triangles" % (t[0], t[1], t[2], sum(1 for d in draws if d.target == t), n)
        for t, n in by_target.most_common()))

    rows = []
    stats = collections.defaultdict(lambda: collections.Counter())
    cached = collections.Counter()
    unsupported = collections.Counter()
    for d in draws:
        d.inscene = d.target == scene
        order = d.indices if d.indices is not None else np.arange(d.indexCount, dtype=np.uint32)
        unique, inverse = np.unique(order, return_inverse=True)
        d.distinct = len(unique)
        d.window = (int(unique.max()) - int(unique.min()) + 1) if len(unique) else 0
        prog = program(d.vs)
        d.elements = prog.fetches() if isinstance(prog, Program) else []
        key = (d.vs, "depth alone" if d.depthOnly else "colour")
        s = stats[key] if (d.inscene or every_target) else collections.Counter()
        s["draws"] += 1
        s["triangles"] += len(d.tris)
        s["indices"] += len(order)
        s["distinct"] += d.distinct
        s["window"] += d.window
        s["joined"] += d.joins
        s["hardware"] += 0 if d.joins else 1
        if cache_entries and (d.inscene or every_target):
            s["shaded%d" % cache_entries] += cache_misses(order, cache_entries)
        d.result = None
        if not (d.inscene or every_target) or not len(d.tris):
            continue
        if not isinstance(prog, Program):
            unsupported[(d.vs, prog)] += len(d.tris)
            s["not run"] += len(d.tris)
            continue
        buffers = {slot: (host_order(f["raw"], f["endian"]), f["first"]) for slot, f in d.fetch.items()}
        try:
            position, _ = prog.run(unique, d.constants, d.booleans, buffers)
        except Unsupported as e:
            unsupported[(d.vs, str(e))] += len(d.tris)
            s["not run"] += len(d.tris)
            continue
        if position is None:
            unsupported[(d.vs, "no position")] += len(d.tris)
            s["not run"] += len(d.tris)
            continue
        # The triangles' corners by place among the distinct vertices.
        lookup = np.zeros(int(unique.max()) + 1, np.int64)
        lookup[unique] = np.arange(len(unique))
        tri = lookup[d.tris]
        p = position.astype(np.float64)[tri]             # T x 3 x 4
        x, y, z, w = p[..., 0], p[..., 1], p[..., 2], p[..., 3]
        vte = d.vte
        xs, xo, ys, yo, zs, zo = d.viewport
        if not (vte & 1): xs = 1.0
        if not (vte & 2): xo = 0.0
        if not (vte & 4): ys = 1.0
        if not (vte & 8): yo = 0.0
        transformed = bool(vte & 1) and bool(vte & 4)
        total = len(tri)
        if transformed:
            outside = ((x < -w).all(1) | (x > w).all(1) | (y < -w).all(1) | (y > w).all(1) |
                       (z < 0).all(1) | (z > w).all(1))
            near = ~outside & ((w <= 0).any(1) | (z < 0).any(1))
            with np.errstate(all="ignore"):
                sx = xo + x / w * xs
                sy = yo + y / w * ys
        else:
            outside = np.zeros(total, bool)
            near = np.zeros(total, bool)
            sx, sy = x, y
        # The scene's own pixels: what the title's viewport spans against what is drawn.
        if d.inscene and drawn_w and transformed and xs:
            kx = drawn_w / (2.0 * abs(xs)) if abs(2.0 * abs(xs) - 1024) < 1 else drawn_w / 1024.0
            ky = drawn_h / 600.0
        else:
            kx = ky = 1.0
        sx, sy = sx * kx, sy * ky
        with np.errstate(all="ignore"):
            area = -0.5 * ((sx[:, 0] * sy[:, 1] - sx[:, 1] * sy[:, 0]) + (sx[:, 1] * sy[:, 2] - sx[:, 2] * sy[:, 1]) +
                           (sx[:, 2] * sy[:, 0] - sx[:, 0] * sy[:, 2]))
        measurable = ~outside & ~near & np.isfinite(area)
        clockwise_front = bool(d.modeCntl & 4)
        front = (area < 0) if clockwise_front else (area > 0)
        cull_front, cull_back = bool(d.modeCntl & 1), bool(d.modeCntl & 2)
        if d.primitive == 8:
            cull_front = cull_back = False
        degenerate = measurable & (area == 0)
        facing_away = measurable & ~degenerate & ((front & cull_front) | (~front & cull_back))
        kept = measurable & ~degenerate & ~facing_away
        size = np.abs(area)
        small = kept & (size < 1.0)
        # No pixel centre inside its bounding box in either direction.
        with np.errstate(all="ignore"):
            lo_x, hi_x = sx.min(1), sx.max(1)
            lo_y, hi_y = sy.min(1), sy.max(1)
            no_centre = kept & ((np.ceil(lo_x - 0.5) > np.floor(hi_x - 0.5)) |
                                (np.ceil(lo_y - 0.5) > np.floor(hi_y - 0.5)))
        d.result = dict(outside=int(outside.sum()), near=int(near.sum()), away=int(facing_away.sum()),
                        degenerate=int(degenerate.sum()), kept=int(kept.sum()), small=int(small.sum()),
                        nocentre=int(no_centre.sum()), pixels=float(size[kept].sum()))
        for k, v in d.result.items():
            s[k] += v
        s["run"] += total

    def line(key, s):
        vs, part = key
        run = s["run"] or 1
        return ("%016X %-11s %4d draws (%4d hardware) %7d tris %8d indices %7d distinct (%.2f a triangle)%s | "
                "outside %5.1f%% away %5.1f%% none %4.1f%% near %4.1f%% | kept %7d: under a pixel %5.1f%%, "
                "no centre %5.1f%%, %6.1f px a triangle%s"
                % (vs, part, s["draws"], s["hardware"], s["triangles"], s["indices"], s["distinct"],
                   s["distinct"] / max(s["triangles"], 1),
                   (" %d shaded with a cache of %d" % (s["shaded%d" % cache_entries], cache_entries)) if cache_entries else "",
                   100.0 * s["outside"] / run, 100.0 * s["away"] / run, 100.0 * s["degenerate"] / run,
                   100.0 * s["near"] / run, s["kept"], 100.0 * s["small"] / max(s["kept"], 1),
                   100.0 * s["nocentre"] / max(s["kept"], 1), s["pixels"] / max(s["kept"], 1),
                   (" (%d triangles not run)" % s["not run"]) if s["not run"] else ""))

    print("\nthe scene's pass by vertex program and part (triangles as the fixed stages take them, of those run):")
    for part in ("depth alone", "colour"):
        total = collections.Counter()
        for key in sorted((k for k in stats if k[1] == part), key=lambda k: -stats[k]["triangles"]):
            print("  " + line(key, stats[key]))
            total.update(stats[key])
        print("  " + line((0, part + " ALL"), total))
    everything = collections.Counter()
    for s in stats.values():
        everything.update(s)
    print("  " + line((0, "ALL"), everything))
    for (vs, why), n in unsupported.most_common():
        print("  not run: %016X (%s): %d triangles" % (vs, why, n))

    print("\nvertex programs of the scene's pass: the buffers each fetches from and the elements it declares")
    seen = set()
    for key in sorted(stats, key=lambda k: -stats[k]["triangles"]):
        vs = key[0]
        if vs in seen:
            continue
        seen.add(vs)
        prog = program(vs)
        if not isinstance(prog, Program):
            print("  %016X: %s" % (vs, prog))
            continue
        by_slot = collections.defaultdict(list)
        for slot, offset, fmt, signed, integer, stride, dest in prog.fetches():
            by_slot[(slot, stride)].append("+%d %s%s%s->%s" % (offset * 4, FORMAT_NAMES.get(fmt, str(fmt)),
                                                                " signed" if signed else "",
                                                                " integer" if integer else "", dest))
        print("  %016X: %s" % (vs, "; ".join("fetch constant %d, stride %d bytes: %s" % (slot, stride * 4, ", ".join(e))
                                              for (slot, stride), e in sorted(by_slot.items()))))

    if tsv:
        with open(tsv, "w") as out:
            out.write("draw\tsurface\tpart\tvs\tps\tprimitive\tindices\tindexed\tindex bits\ttriangles\tdistinct vertices\t"
                      "vertex window\tinstances\tjoins the hardware draw before\tbuffers (fetch constant:stride bytes:"
                      "address)\telements\toutside\taway\tno area\tnear plane\tkept\tunder a pixel\tno pixel centre\n")
            for d in draws:
                r = d.result or {}
                out.write("\t".join(str(v) for v in (
                    d.ordinal, "%d %dx tile %d" % d.target, "depth alone" if d.depthOnly else "colour",
                    "%016X" % d.vs, "%016X" % d.ps, PRIMITIVES.get(d.primitive, d.primitive), d.indexCount,
                    "indexed" if d.indexed else "auto", (32 if d.index32 else 16) if d.indexed else "",
                    len(d.tris), d.distinct, d.window, 1, d.joins,
                    " ".join("%d:%d:%08X" % (slot, f["stride"] * 4, f["physical"]) for slot, f in sorted(d.fetch.items())),
                    " ".join("%d+%d:%s" % (e[0], e[1] * 4, FORMAT_NAMES.get(e[2], e[2])) for e in d.elements),
                    r.get("outside", ""), r.get("away", ""), r.get("degenerate", ""), r.get("near", ""),
                    r.get("kept", ""), r.get("small", ""), r.get("nocentre", ""))) + "\n")
        print("\nwrote " + tsv)


if __name__ == "__main__":
    main()
