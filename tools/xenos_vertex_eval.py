#!/usr/bin/env python3
"""Run a Xenos vertex program on a PC, many vertices at once (numpy).

For counting what a frame's triangles come to (tools/drawlist_report.py): the
program's own position for every vertex a draw names, from the microcode the
title loaded (MW2_DUMP_SHADERS), its constants and its vertex buffers as
MW2_DUMP_DRAWS wrote them. The operations are the runtime translator's
(runtime/gpu/vulkan/shader_translator.cpp), one for one; what the translator
has no form of, and control flow other than a line of exec blocks (which is
every vertex program of the titles), raises Unsupported.
"""
import numpy as np

from xenos_isa import Alu, Fetch, decode
from xenos_shader import decode_control_flow

EXEC = (1, 2)
COND_EXEC = (3, 4)
COND_EXEC_PRED = (5, 6, 13, 14)
FLT_MAX = np.float32(3.402823466e+38)

# format -> (count, widths, offsets, words, kind)
FORMATS = {
    6:  (4, (8, 8, 8, 8),     (0, 8, 16, 24),  (0, 0, 0, 0), "packed"),
    7:  (4, (10, 10, 10, 2),  (0, 10, 20, 30), (0, 0, 0, 0), "packed"),
    16: (3, (11, 11, 10, 0),  (0, 11, 22, 0),  (0, 0, 0, 0), "packed"),
    17: (3, (10, 11, 11, 0),  (0, 10, 21, 0),  (0, 0, 0, 0), "packed"),
    25: (2, (16, 16, 0, 0),   (0, 16, 0, 0),   (0, 0, 0, 0), "packed"),
    26: (4, (16, 16, 16, 16), (0, 16, 0, 16),  (0, 0, 1, 1), "packed"),
    33: (1, (32, 0, 0, 0),    (0, 0, 0, 0),    (0, 0, 0, 0), "packed"),
    34: (2, (32, 32, 0, 0),   (0, 0, 0, 0),    (0, 1, 0, 0), "packed"),
    35: (4, (32, 32, 32, 32), (0, 0, 0, 0),    (0, 1, 2, 3), "packed"),
    31: (2, (16, 16, 0, 0),   (0, 0, 0, 0),    (0, 0, 0, 0), "half"),
    32: (4, (16, 16, 16, 16), (0, 0, 0, 0),    (0, 0, 1, 1), "half"),
    36: (1, (32, 0, 0, 0),    (0, 0, 0, 0),    (0, 0, 0, 0), "float"),
    37: (2, (32, 32, 0, 0),   (0, 0, 0, 0),    (0, 1, 0, 0), "float"),
    38: (4, (32, 32, 32, 32), (0, 0, 0, 0),    (0, 1, 2, 3), "float"),
    57: (3, (32, 32, 32, 0),  (0, 0, 0, 0),    (0, 1, 2, 0), "float"),
}
FORMAT_NAMES = {
    6: "8_8_8_8", 7: "2_10_10_10", 16: "10_11_11", 17: "11_11_10", 25: "16_16", 26: "16_16_16_16",
    31: "16_16_FLOAT", 32: "16_16_16_16_FLOAT", 33: "32", 34: "32_32", 35: "32_32_32_32",
    36: "32_FLOAT", 37: "32_32_FLOAT", 38: "32_32_32_32_FLOAT", 57: "32_32_32_FLOAT",
}


class Unsupported(Exception):
    pass


def host_order(raw, endian):
    """A window of guest dwords (read little-endian) as the host's, by the fetch constant's endianness."""
    raw = raw.astype(np.uint32)
    if endian == 1:
        return ((raw & 0x00FF00FF) << 8) | ((raw >> 8) & 0x00FF00FF)
    if endian == 2:
        return raw.byteswap()
    if endian == 3:
        return (raw >> 16) | (raw << 16)
    return raw


class Program:
    def __init__(self, words):
        self.words = words
        self.flow, ok = decode_control_flow(words)
        if not ok:
            raise Unsupported("control flow does not end")
        self.blocks = []
        for cf in self.flow:
            if cf.opcode in EXEC or cf.opcode in COND_EXEC or cf.opcode in COND_EXEC_PRED:
                ops = [decode(words, cf.address + n, cf.is_fetch(n)) for n in range(cf.count)]
                self.blocks.append((cf, ops))
            elif cf.opcode in (0, 12, 15):
                continue
            else:
                raise Unsupported("control flow " + cf.name)

    def fetches(self):
        """The vertex fetches as declared elements: (slot, offset, format, signed, integer, stride, components)."""
        out = []
        slot = stride = None
        for cf, ops in self.blocks:
            for op in ops:
                if not isinstance(op, Fetch) or not op.is_vertex:
                    continue
                if not op.is_mini_fetch:
                    slot = op.vertex_const_index * 3 + op.vertex_const_sel
                    stride = op.vertex_stride
                reads = any(((op.dst_swizzle >> (3 * c)) & 7) < 4 for c in range(4))
                if not reads:
                    continue
                signed = bool((op.w[1] >> 12) & 1)
                integer = bool((op.w[1] >> 13) & 1)
                out.append((slot, op.vertex_offset, op.vertex_format, signed, integer, stride, op.destination()))
        return out

    # ---- running ------------------------------------------------------------
    def run(self, indices, constants, booleans, buffers):
        """`indices`: the title's vertex indices (uint32, N). `constants`: 256x4 float32.
        `booleans`: 8 uint32. `buffers`: slot -> (host-order dwords, first dword of the window).
        Returns (position Nx4, interpolators written {n: Nx4})."""
        n = len(indices)
        f32 = np.float32
        self.n = n
        self.temps = np.zeros((64, n, 4), f32)
        self.temps[0, :, 0] = indices.astype(f32)
        self.constants = constants
        self.predicate = np.zeros(n, bool)
        self.previous = np.zeros(n, f32)
        self.have_previous = False
        self.exports = {}
        self.buffers = buffers
        self.fetch_base = None      # dword address of the vertex, per vertex
        self.fetch_slot = None
        with np.errstate(all="ignore"):
            for cf, ops in self.blocks:
                condition = None
                if cf.opcode in COND_EXEC:
                    address = (cf.dword1 >> 2) & 0xFF
                    wanted = bool((cf.dword1 >> 10) & 1)
                    if bool((int(booleans[address // 32]) >> (address % 32)) & 1) != wanted:
                        continue
                elif cf.opcode in COND_EXEC_PRED:
                    wanted = bool((cf.dword1 >> 10) & 1)
                    condition = self.predicate == wanted
                for op in ops:
                    if isinstance(op, Fetch):
                        self.fetch(op, condition)
                    else:
                        self.alu(op, condition)
        position = self.exports.get(62)
        return position, {k: v for k, v in self.exports.items() if k < 16}

    def combine(self, outer, op_predicated, op_condition):
        if not op_predicated:
            return outer
        own = self.predicate == op_condition
        return own if outer is None else (outer & own)

    def store(self, target, value, mask, condition):
        """target: an (N,4) array to write into; value (N,4); mask: 4 bits."""
        if not mask:
            return
        for c in range(4):
            if not mask & (1 << c):
                continue
            if condition is None:
                target[:, c] = value[:, c]
            else:
                target[:, c] = np.where(condition, value[:, c], target[:, c])

    @staticmethod
    def swizzled(swizzle, component):
        return ((swizzle >> (2 * component)) + component) & 3

    def source(self, op, i):
        reg = op.src_reg(i)
        if op.src_is_temp(i):
            if reg & 0x40:
                raise Unsupported("aL-relative temporary")
            value = self.temps[reg & 0x3F]
            absolute = bool(reg & 0x80)
        else:
            if self.constant_addressed(op, i):
                raise Unsupported("relative constant")
            value = np.broadcast_to(self.constants[reg], (self.n, 4))
            absolute = op.abs_constants
        swizzle = op.src_swizzle(i)
        order = [self.swizzled(swizzle, c) for c in range(4)]
        value = value[:, order]
        if absolute:
            value = np.abs(value)
        if op.src_negate(i):
            value = -value
        return value

    @staticmethod
    def constant_addressed(op, i):
        c0, c1 = op.const_0_rel_abs, op.const_1_rel_abs
        if i == 1:
            return c0
        if i == 2:
            return c0 if op.src_is_temp(1) else c1
        return c0 if (op.src_is_temp(1) and op.src_is_temp(2)) else c1

    def vector(self, op):
        code = op.vector_opcode
        count = {8: 1, 9: 1, 10: 1, 19: 1, 11: 3, 12: 3, 13: 3, 14: 3, 17: 3}.get(code, 2)
        a = self.source(op, 1) if count >= 1 else None
        b = self.source(op, 2) if count >= 2 else None
        c = self.source(op, 3) if count >= 3 else None
        f32 = np.float32
        one, zero = f32(1), f32(0)

        def splat(v):
            return np.repeat(v[:, None], 4, axis=1).astype(f32)

        def dot(k):
            total = a[:, 0] * b[:, 0]
            for i in range(1, k):
                total = a[:, i] * b[:, i] + total
            return splat(total)

        def push(compare):
            both_w = (a[:, 3] == 0) & compare(b[:, 3])
            self.predicate = both_w
            restart = (a[:, 0] == 0) & compare(b[:, 0])
            return splat(np.where(restart, f32(-1), a[:, 0]) + one)

        if code == 0: return a + b
        if code == 1: return a * b
        if code == 2: return np.maximum(a, b)
        if code == 3: return np.minimum(a, b)
        if code == 4: return np.where(a == b, one, zero).astype(f32)
        if code == 5: return np.where(a > b, one, zero).astype(f32)
        if code == 6: return np.where(a >= b, one, zero).astype(f32)
        if code == 7: return np.where(a != b, one, zero).astype(f32)
        if code == 8: return (a - np.floor(a)).astype(f32)
        if code == 9: return np.trunc(a)
        if code == 10: return np.floor(a)
        if code == 11: return a * b + c
        if code == 12: return np.where(a == 0, b, c)
        if code == 13: return np.where(a >= 0, b, c)
        if code == 14: return np.where(a > 0, b, c)
        if code == 15: return dot(4)
        if code == 16: return dot(3)
        if code == 17: return splat(a[:, 0] * b[:, 0] + a[:, 1] * b[:, 1] + c[:, 0])
        if code == 19: return splat(np.max(a, axis=1))
        if code == 20: return push(lambda v: v == 0)
        if code == 21: return push(lambda v: v != 0)
        if code == 22: return push(lambda v: v > 0)
        if code == 23: return push(lambda v: v >= 0)
        if code in (24, 25, 26, 27): return np.zeros((self.n, 4), f32)
        raise Unsupported("vector opcode %d" % code)

    def scalar(self, op):
        code = op.scalar_opcode
        f32 = np.float32
        one, zero = f32(1), f32(0)

        def splat(v):
            return np.repeat(np.asarray(v, f32)[:, None], 4, axis=1)

        if code == 50:      # retain_prev
            return splat(self.previous) if self.have_previous else None
        if code == 33:      # setp_clr
            self.predicate = np.zeros(self.n, bool)
            self.previous = np.full(self.n, FLT_MAX, f32)
            self.have_previous = True
            return splat(self.previous)
        if 42 <= code <= 47:
            swizzle = op.src_swizzle(3)
            reg = op.src_reg(3)
            if self.constant_addressed(op, 3):
                raise Unsupported("relative constant")
            constant = np.broadcast_to(self.constants[reg], (self.n, 4))
            temp = self.temps[op.scalar_const_reg & 0x3F]
            x = constant[:, self.swizzled(swizzle, 3)]
            y = temp[:, self.swizzled(swizzle, 0)]
            if op.abs_constants:
                x, y = np.abs(x), np.abs(y)
            if op.src_negate(3):
                x, y = -x, -y
        else:
            source = self.source(op, 3)
            vector_count = {8: 1, 9: 1, 10: 1, 19: 1, 11: 3, 12: 3, 13: 3, 14: 3, 17: 3}.get(op.vector_opcode, 2)
            x = source[:, 3]
            y = source[:, 2 if vector_count == 3 else 0]

        def compare(mask):
            return np.where(mask, one, zero).astype(f32)

        prev = self.previous
        if code == 0: r = x + y
        elif code == 2: r = x * y
        elif code == 25: r = x - y
        elif code == 4:
            bad = (prev == -FLT_MAX) | ~(y >= 0)
            r = np.where(bad, -FLT_MAX, x * prev)
        elif code == 5: r = np.maximum(x, y)
        elif code in (23, 24): r = np.maximum(x, y)     # a0 is not kept: relative constants are refused
        elif code == 6: r = np.minimum(x, y)
        elif code == 7: r = compare(x == 0)
        elif code == 8: r = compare(x > 0)
        elif code == 9: r = compare(x >= 0)
        elif code == 10: r = compare(x != 0)
        elif code == 11: r = x - np.floor(x)
        elif code == 12: r = np.trunc(x)
        elif code == 13: r = np.floor(x)
        elif code == 14: r = np.exp2(x)
        elif code in (15, 16): r = np.log2(x)
        elif code == 40: r = np.sqrt(x)
        elif code == 48: r = np.sin(x)
        elif code == 49: r = np.cos(x)
        elif code in (17, 18, 19): r = one / x
        elif code in (20, 21, 22): r = one / np.sqrt(x)
        elif code == 1: r = x + prev
        elif code == 3: r = x * prev
        elif code == 26: r = x - prev
        elif code in (42, 43): r = x * y
        elif code in (44, 45): r = x + y
        elif code in (46, 47): r = x - y
        elif code in (27, 28, 29, 30, 34):
            held = {28: x != 0, 29: x > 0, 30: x >= 0}.get(code, x == 0)
            self.predicate = held
            r = np.where(held, zero, x if code == 34 else one)
        elif code in (35, 36, 37, 38, 39):
            against = one if code == 39 else zero
            fired = {36: x > against, 37: x >= against, 38: x != against}.get(code, x == against)
            r = compare(fired)
        elif code == 31:
            is_one = x == 1
            self.predicate = is_one
            r = np.where(is_one, zero, np.where(x == 0, one, x))
        elif code == 32:
            lowered = x - one
            held = lowered <= 0
            self.predicate = held
            r = np.where(held, zero, lowered)
        else:
            raise Unsupported("scalar opcode %d" % code)
        r = np.asarray(r, f32)
        self.previous = r
        self.have_previous = True
        return splat(r)

    def alu(self, op, outer):
        condition = self.combine(outer, op.is_predicated, op.predicate_condition)
        vwm, swm = op.vector_write_mask, op.scalar_write_mask
        export = op.is_export
        vector_mask = (vwm & ~swm) if export else vwm
        scalar_mask = (swm & ~vwm) if export else swm
        vector_result = None
        if vector_mask:
            vector_result = self.vector(op)
            if op.vector_clamp:
                vector_result = np.clip(vector_result, 0, 1)
        scalar_result = None
        if swm or op.scalar_opcode != 50:
            scalar_result = self.scalar(op)
            if scalar_result is not None and op.scalar_clamp:
                scalar_result = np.clip(scalar_result, 0, 1)
        if not export:
            if op.vector_dest_relative or op.scalar_dest_relative:
                raise Unsupported("relative destination")
            if vwm and vector_result is not None:
                self.store(self.temps[op.vector_dest], vector_result, vwm, condition)
            if swm and scalar_result is not None:
                self.store(self.temps[op.scalar_dest], scalar_result, swm, condition)
            return
        dest = op.vector_dest
        if dest not in self.exports:
            self.exports[dest] = np.zeros((self.n, 4), np.float32)
        target = self.exports[dest]
        if vector_result is not None:
            self.store(target, vector_result, vector_mask, condition)
        if scalar_result is not None:
            self.store(target, scalar_result, scalar_mask, condition)
        if op.scalar_dest_relative:
            self.store(target, np.zeros((self.n, 4), np.float32), 0xF & ~(vwm | swm), condition)
        self.store(target, np.ones((self.n, 4), np.float32), vwm & swm, condition)

    def dword(self, slot, address):
        data, first = self.buffers.get(slot, (None, 0))
        if data is None or not len(data):
            return np.zeros(self.n, np.uint32)
        at = address.astype(np.int64) - first
        inside = (at >= 0) & (at < len(data))
        return np.where(inside, data[np.clip(at, 0, len(data) - 1)], 0).astype(np.uint32)

    def fetch(self, op, outer):
        if not op.is_vertex:
            raise Unsupported("fetch " + op.name)
        if not op.is_mini_fetch:
            self.fetch_slot = op.vertex_const_index * 3 + op.vertex_const_sel
            index = self.temps[op.src_reg][:, op.vertex_src_swizzle]
            index = np.where(index > 0, index, 0).astype(np.uint32)
            self.fetch_base = index.astype(np.int64) * op.vertex_stride
        if self.fetch_base is None:
            raise Unsupported("mini fetch with no full fetch before it")
        selects = [(op.dst_swizzle >> (3 * c)) & 7 for c in range(4)]
        if not any(s < 6 for s in selects):
            return
        components = []
        if any(s < 4 for s in selects):
            layout = FORMATS.get(op.vertex_format)
            if not layout:
                raise Unsupported("vertex format %d" % op.vertex_format)
            count, widths, offsets, words, kind = layout
            signed = bool((op.w[1] >> 12) & 1)
            integer = bool((op.w[1] >> 13) & 1)
            address = self.fetch_base + op.vertex_offset
            loaded = {}

            def word(i):
                if i not in loaded:
                    loaded[i] = self.dword(self.fetch_slot, address + i)
                return loaded[i]

            for i in range(count):
                w = word(words[i])
                if kind == "float":
                    value = w.view(np.float32)
                elif kind == "half":
                    half = ((w >> (16 * (i & 1))) & 0xFFFF).astype(np.uint16)
                    value = half.view(np.float16).astype(np.float32)
                else:
                    width = widths[i]
                    field = (w >> offsets[i]) & ((1 << width) - 1 if width < 32 else 0xFFFFFFFF)
                    if signed:
                        value = field.astype(np.int64)
                        if width < 32:
                            value = np.where(field & (1 << (width - 1)), value - (1 << width), value)
                        else:
                            value = field.astype(np.int32).astype(np.int64)
                        top = float((1 << (width - 1)) - 1)
                    else:
                        value = field.astype(np.int64)
                        top = float((1 << width) - 1)
                    value = value.astype(np.float32)
                    if not integer:
                        value = value * np.float32(1.0 / top)
                components.append(np.asarray(value, np.float32))
            adjust = op.vertex_exp_adjust
            if adjust:
                components = [c * np.float32(2.0 ** adjust) for c in components]
        condition = self.combine(outer, op.is_predicated, bool((op.w[2] >> 31) & 1))
        target = self.temps[op.dst_reg & 0x3F]
        result = target.copy()
        for c in range(4):
            s = selects[c]
            if s < 4:
                result[:, c] = components[s] if s < len(components) else 0.0
            elif s == 4:
                result[:, c] = 0.0
            elif s == 5:
                result[:, c] = 1.0
        self.store(target, result, 0xF, condition)
