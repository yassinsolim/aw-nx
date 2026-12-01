#!/usr/bin/env python3
"""aw-nx (2026-12-01): Advanced Warfare's four skinning kernels (sub_825B9928, sub_825B9BD8, sub_825BA7E8,
sub_825BAD60: one, two, three and four bones a vertex; inlined into sub_825BB460's copy) as hand natives over four
vertices a register, written by this tool from the kernels' own generated statements.

The kernels are compiled VMX: one vertex in a register (x, y, z, w), about 150 vector instructions a vertex, a third of
them shuffles, two vertices stored as 48 bytes. On the console the copy of the two-bone loop is 1,105 host
instructions for four vertices. Here the first vertex of each kernel's loop is followed lane by lane through the
statements of app/generated/hot/n_825BB460.h (every multiply, fused multiply-add, add, compare, conversion and bit
operation of the original, with the original's operands in the original's order; a shuffle only names another lane),
and the lane operations are written out once with each operand holding that lane of four vertices. The results are
the same bits: no operation is reordered, merged or replaced, only done for four vertices at a time. Checked by
tools/test_aw_skin.cpp (the natives against the generated copies on random and hostile inputs, qemu-aarch64 and
x86-64) and by the guard on the console.

What is taken as given, and checked by the native at every call (it declines otherwise and the copy runs):
  - the three permute controls the game's start-up code writes (0x843A3730, 0x843A3640, 0x843A3840) and the weight's
    (0x849C6EB0) select what ASSUME says in the bytes that reach an output;
  - the output is 16-byte aligned (the stores are stvx), the blend data is at an even address (the weights are read
    by lvlx), and nothing the kernel reads overlaps what it writes (four vertices are read before the first is stored).

  python tools/aw_skin_soa.py            writes app/src/cpu/hot/aw_skin_natives.h
  python tools/aw_skin_soa.py --check    exit 1 if the header on disk is not what the tool writes now
"""
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEADER = os.path.join(ROOT, 'app', 'generated', 'hot', 'n_825BB460.h')
IMAGE = os.path.join(ROOT, 'out', 'renut_image.bin')
OUT = os.path.join(ROOT, 'app', 'src', 'cpu', 'hot', 'aw_skin_natives.h')

# The run-time tables (zero in the image) as the kernels need them: the bytes of each permute control that reach an
# output; None: not needed.
X = None
ASSUME = {
    0x843A3730: [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0x1C, 0x1D, 0x1E, 0x1F],   # a's x, y, z and b's w
    0x843A3640: [X] * 8 + [0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17],        # words 2, 3: b's words 0, 1
    0x843A3840: [8, 9, 10, 11, 12, 13, 14, 15] + [X] * 8,                          # words 0, 1: a's words 2, 3
}
WEIGHT_TABLE = 0x849C6EB0   # every word: two bytes of b (zero), then a's bytes 0 and 1

# name, bones' offsets in a vertex's blend record, shift of a bone's offset, rows of a bone, weights' offsets, bytes
# of a blend record, the tables the kernel copies to the stack (offset under r1, table), vertices done for a count.
KERNELS = [
    ('825B9928', [0], 0, [0, 16, 32, 48], [], 2, [], '((count + 1u) & ~1u)'),
    ('825B9BD8', [0, 2], 1, [0, 16], [4], 6, [(160, 0x843A3640), (144, 0x843A3840)],
     '((count & ~3u) + ((count & 3u) ? 2u : 0u))'),
    ('825BA7E8', [0, 2, 6], 1, [0, 16], [4, 8], 10, [(144, 0x843A3840)], '((count + 1u) & ~1u)'),
    ('825BAD60', [0, 2, 6, 10], 1, [0, 16], [4, 8, 12], 14, [(144, 0x843A3840)], '((count + 1u) & ~1u)'),
]


# --- the copies' statements in a short form -------------------------------------------------------------------------
def compact(lines):
    out = []
    for l in lines:
        l = l.strip()
        if 's.Stopped()' in l or l.startswith('s.Hit') or l.startswith('PPC') or not l:
            continue
        l = re.sub(r'\b(?:l_|ctx\.)([rv]\d+)\b', r'\1', l)
        # ssasr_copy_rewrites' vector copies as bytes: a table loaded and stored again without the two byte reversals
        m = re.fullmatch(r'/\*raw\*/ (rraw_v\d+) = simde_mm_load_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(ea\)\); '
                         r'simde_mm_store_si128\(\(simde__m128i\*\)(v\d+)\.u8, REX_BSWAP128\(\1\)\);', l)
        if m:
            out += [f'{m.group(2)} = LVX(ea)', f'{m.group(1)} = {m.group(2)}']
            continue
        m = re.fullmatch(r'if \(s\.Note\(\(u32\)\(ea\), 16\)\) simde_mm_store_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(ea\), '
                         r'(rraw_v\d+)\);', l)
        if m:
            out.append(f'STACK(ea) = {m.group(1)}')
            continue
        if 'raw decl' in l:
            continue
        l = re.sub(r'simde_mm_load_(?:ps|si128)\(\(?(?:simde__m128i\*\))?(v\d+|vTemp)\.\w+\)', r'\1', l)
        l = re.sub(r'simde_mm_store_(?:ps|si128)\(\(?(?:simde__m128i\*\))?(v\d+|vTemp)\.\w+, (.*)\);$', r'\1 = \2', l)
        l = re.sub(r'REX_BSWAP128\(simde_mm_load_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(ea\)\)\)', 'LVX(ea)', l)
        l = re.sub(r'simde_mm_shuffle_epi32\((v\d+), (0x[0-9A-F]+)\)',
                   lambda m: 'splat%d(%s)' % ({'0xFF': 0, '0xAA': 1, '0x55': 2, '0x0': 3}[m.group(2)], m.group(1))
                   if m.group(2) in ('0xFF', '0xAA', '0x55', '0x0') else m.group(0), l)
        l = l.replace('simde_mm_', '').replace('rex::ppc::', '')
        l = re.sub(r'if \(s\.Note\(\(u32\)\(ea\), 16\)\) REX_CARD\(ea\), store_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(ea\), '
                   r'REX_BSWAP128\((v\d+)\)\);', r'STVX(ea) = \1', l)
        out.append(l)
    return out


def kernel_lines(name):
    """The statements of f_sub_<name> from after its two prefetch loops to its loop's third store (the first pair)."""
    src = open(HEADER, encoding='utf-8').read().splitlines()
    start = next(i for i, l in enumerate(src) if re.match(r'\[\[gnu::[a-z_, :]+\]\] static (?:inline )?void f_sub_' + name + r'\(', l)
                 and l.endswith('{'))
    end = next(i for i in range(start, len(src)) if src[i] == '}')
    body = compact(src[start + 1:end])
    labels = [i for i, l in enumerate(body) if re.fullmatch(r'loc_[0-9A-F]{8}:', l)]
    # the setup starts at the label the second prefetch loop leaves to (the fourth forward label), the loop is the
    # last label before the first vector store
    store = [i for i, l in enumerate(body) if l.startswith('STVX(ea)')]
    back = [i for i in labels if any(('goto ' + body[i][:-1]) in l and k > i for k, l in enumerate(body))]
    loop = max(i for i in back if i < store[0])
    prefetch = [i for i in back if i < loop]
    assert len(prefetch) == 2, (name, prefetch)
    setup = next(i for i in labels if i > prefetch[1])
    return body[setup:loop], body[loop + 1:store[2] + 1]


# --- the lanes --------------------------------------------------------------------------------------------------------
class Graph:
    def __init__(self, image):
        self.nodes = []
        self.index = {}
        self.stack = {}
        self.stores = []
        self.notes = []
        self.image = image

    def N(self, *t):
        i = self.index.get(t)
        if i is None:
            i = len(self.nodes)
            self.nodes.append(t)
            self.index[t] = i
        return i


class Sym:
    """An integer register: a 32-bit constant plus atoms (strings) with coefficients."""

    def __init__(self, c=0, terms=None):
        self.c = c & 0xFFFFFFFF
        self.t = dict(terms or {})

    @staticmethod
    def of(x):
        return x if isinstance(x, Sym) else Sym(int(x))

    def const(self):
        return not self.t

    def __add__(self, o):
        o = Sym.of(o)
        t = dict(self.t)
        for k, v in o.t.items():
            t[k] = t.get(k, 0) + v
            if not t[k]:
                del t[k]
        return Sym(self.c + o.c, t)
    __radd__ = __add__

    def __sub__(self, o):
        o = Sym.of(o)
        return self + Sym(-o.c, {k: -v for k, v in o.t.items()})

    def atom(self, s):
        return Sym(0, {s: 1})

    def __rshift__(self, n):
        return Sym(self.c >> n) if self.const() else self.atom(f'({self!r}>>{n})')

    def __lshift__(self, n):
        return Sym(self.c << n) if self.const() else self.atom(f'({self!r}<<{n})')

    def __and__(self, m):
        if self.const():
            return Sym(self.c & m)
        if m == ~0xF:
            return self.atom(f'AL({self!r})')
        return self.atom(f'({self!r}&{m:#x})')

    def __repr__(self):
        c = self.c
        if c >= 0x80000000 and not self.t:
            return f'{c:#010x}'
        if c >= 0x80000000:
            c -= 1 << 32
        parts = [(k if v == 1 else f'{v}*{k}') for k, v in sorted(self.t.items())]
        if c or not parts:
            parts.append(f'{c:#x}' if abs(c) > 9 else str(c))
        return '+'.join(parts).replace('+-', '-')


def environment(g):
    N = g.N

    def lanes(f):
        return lambda *a: [f(*[x[j] for x in a]) for j in range(4)]

    def LVX(ea):
        name = repr(Sym.of(ea))
        if name in g.stack:
            return list(g.stack[name])
        m = re.fullmatch(r'AL\((0x[0-9a-f]+)\)', name) or re.fullmatch(r'(0x[0-9a-f]+)', name)
        if m:
            a = int(m.group(1), 16)
            if 0x82033000 <= a < 0x82034000:   # read-only data: the image's words (REX_RO_V128 folds the same)
                w = struct.unpack('>4I', g.image[a - 0x82000000:a - 0x82000000 + 16])
                return [N('k', w[3 - j]) for j in range(4)]
            return [N('ktab', a, j) for j in range(4)]
        return [N('in', name, j) for j in range(4)]

    def RO(a, hi, lo):
        return [N('k', lo & 0xFFFFFFFF), N('k', lo >> 32), N('k', hi & 0xFFFFFFFF), N('k', hi >> 32)]

    def LVLRX(a, b):
        d = Sym.of(b) - Sym.of(a)
        assert d.const() and d.c == 16, (a, b)
        return [N('in', f'SRC[{Sym.of(a)!r}]', j) for j in range(4)]

    def perm(a, b, c):
        t = g.nodes[c[0]]
        assert t[0] == 'ktab' and all(g.nodes[x] == ('ktab', t[1], j) for j, x in enumerate(c)), 'control is no table'
        if isinstance(a, tuple) and a[0] == 'lvlx':
            assert all(g.nodes[x] == ('k', 0) for x in b) and t[1] == WEIGHT_TABLE, 'the weight permute'
            return [N('wt', a[1])] * 4
        ctl = ASSUME[t[1]]
        out = [None] * 4
        for w in range(4):
            by = ctl[4 * w:4 * w + 4]
            if by[0] is None:
                out[3 - w] = N('undef', t[1], w)
                continue
            assert by[0] % 4 == 0 and by == [by[0] + k for k in range(4)], by
            src = b if by[0] & 0x10 else a
            out[3 - w] = src[3 - ((by[0] & 0xF) >> 2)]
        return out

    def s16(v):
        assert all(g.nodes[x][0] == 'in' and g.nodes[x][2] == j for j, x in enumerate(v))
        return [N('s16', g.nodes[v[0]][1], j) for j in range(4)]

    def dp(a, b, imm):
        assert imm == 0xFF
        p = [N('mul', a[j], b[j]) for j in range(4)]   # rex_dp_ps_: (p0 + p1) + (p2 + p3)
        return [N('add', N('add', p[0], p[1]), N('add', p[2], p[3]))] * 4

    def INS(k):
        def f(v, p):
            v = list(v)
            v[k] = p
            return v
        return f

    def op(n, count):
        return lanes(lambda *a: N(n, *a))

    def cfsx(v, n):   # vcfsx of a known splat (tools/vec_const_fold.py folds it in the inlined copies)
        out = []
        for x in v:
            t = g.nodes[x]
            assert t[0] == 'k', 'vcfsx of a value that is not a constant'
            i = t[1] - (1 << 32) if t[1] & 0x80000000 else t[1]
            f = struct.unpack('<I', struct.pack('<f', i / float(1 << n)))[0]
            assert struct.unpack('<f', struct.pack('<I', f))[0] * (1 << n) == i
            out.append(N('k', f))
        return out

    env = dict(LVX=LVX, REX_VCFSX_N=cfsx, REX_RO_V128=RO, set1_epi32=lambda x: [N('k', x & 0xFFFFFFFF)] * 4, REX_LVLRX_OR=LVLRX,
               LVLX=lambda a: ('lvlx', repr(Sym.of(a))), perm_epi8_=perm, S16=s16,
               shuffle_epi32=lambda v, imm: [v[(imm >> (2 * j)) & 3] for j in range(4)], dp_ps=dp,
               UNPACK=lambda v: [N('upk0', v[0]), N('upk1', v[0]), N('upk2', v[0]), N('upk3', v[0])],
               PACK=lambda v: N('pack', *v), INS0=INS(0), INS1=INS(1), INS2=INS(2), INS3=INS(3),
               mul_ps=op('mul', 2), add_ps=op('add', 2), sub_ps=op('sub', 2), REX_VMADDFP=op('madd', 3),
               REX_VNMSUBFP=op('nmsub', 3), and_si128=op('and', 2), or_si128=op('or', 2),
               andnot_si128=op('andnot', 2), REX_VRSQRTEFP=op('rsqrte', 1),
               REX_VCFUX_N=lambda v, n: [N('cfux%d' % n, x) for x in v], cvtepi32_ps=op('i2f', 1),
               splat0=lambda v: [v[3]] * 4, splat1=lambda v: [v[2]] * 4, splat2=lambda v: [v[1]] * 4,
               splat3=lambda v: [v[0]] * 4, U16=lambda a: Sym(0, {f'U16[{Sym.of(a)!r}]': 1}), int=int)
    for r in list(range(1, 13)) + list(range(14, 32)):
        env[f'r{r}'] = Sym(0, {f'r{r}': 1})
    return env


def join(body):
    """The unpack and pack sequences as one statement each."""
    st = []
    i = 0
    while i < len(body):
        l = body[i]
        m = re.match(r'temp\.s32 = \((v\d+)\.s32\[0\] << 22\) >> 22;', l)
        if m:
            want = ['temp.s32 = (%s.s32[0] << 22) >> 22;', 'vTemp.s32[0] = temp.s32 == -512 ? 0x7FC00000 : (temp.s32 + 0x40400000);',
                    None, 'temp.s32 = (%s.s32[0] << 12) >> 22;', 'vTemp.s32[0] = temp.s32 + 0x40400000;', None,
                    'temp.s32 = (%s.s32[0] << 2) >> 22;', 'vTemp.s32[0] = temp.s32 + 0x40400000;', None,
                    'vTemp.u32[0] = (%s.u32[0] >> 30) | 0x3F800000;', None]
            dst = re.match(r'(v\d+)\.u32\[3\] = vTemp\.u32\[0\];', body[i + 2]).group(1)
            for k, w in enumerate(want):
                got = body[i + k]
                if w is None:
                    assert got == f'{dst}.u32[{3 - k // 3}] = vTemp.u32[0];', got
                else:
                    assert got == (w % m.group(1) if '%s' in w else w), got
            st.append(f'{dst} = UNPACK({m.group(1)})')
            i += 11
            continue
        m = re.match(r'REX_VPKD3D_2101010\(vTemp, temp, (v\d+)\);', l)
        if m:
            d = re.fullmatch(r'(v\d+)\.u32\[(\d)\] = vTemp\.u32\[0\];', body[i + 1])
            st.append(f'{d.group(1)} = INS{d.group(2)}({d.group(1)}, PACK({m.group(1)}))')
            i += 2
            continue
        m = re.match(r'store_si128\(\(simde__m128i\*\)(v\d+)\.u32, (.*?)\);', l)
        if m:
            l = f'{m.group(1)} = {m.group(2)}'
        st.append(l)
        i += 1
    return st


SKIP = ('REX_PREFETCH', 'ctx.fpscr', '--ctr', 'if (cr', 'cr', 'loc_', 'goto', 'ctr.', 'if (!cr', 'if (ctr', 'REX_CARD_RUN',
        'REX_FUNC_PROLOGUE', 'uint32_t ea', 'r12.u64 = ctx.lr')


def run(g, env, lines, in_setup):
    for l in join(lines):
        l = l.split('//')[0].strip().rstrip(';')
        if not l or l.startswith(SKIP):
            continue
        l = re.sub(r'\.(u|s)(32|64)\b', '', l)
        l = l.replace('(uint32_t)', '')
        l = re.sub(r'(0x[0-9A-Fa-f]+)ull', r'\1', l)
        l = re.sub(r'REX_LOAD_D_U16\((\w+), (-?\d+)\)', r'U16(\1 + \2)', l)
        l = re.sub(r'REX_LOAD_U16\((\w+)\)', r'U16(\1)', l)
        l = re.sub(r'REX_SHUFFLE_TABLE\(load_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(temp & ~0xF\)\), '
                   r'&VectorMaskL\[\(temp & 0xF\) \* 16\]\)', 'LVLX(temp)', l)
        l = re.sub(r'cvtepi16_epi32\(unpackhi_epi64\((v\d+), \1\)\)', r'S16(\1)', l)
        m = re.match(r'if \(s\.Note\(\(u32\)\(ea\), 16\)\) store_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(ea\), '
                     r'REX_BSWAP128\((v\d+)\)\)', l)
        m = m or re.match(r'STACK\(ea\) = (\w+)', l)
        if m:   # a store to the stack (no card)
            assert in_setup
            v = env[m.group(1)]
            t = g.nodes[v[0]]
            assert t[0] == 'ktab' and all(g.nodes[x] == ('ktab', t[1], j) for j, x in enumerate(v))
            g.stack[repr(Sym.of(env['ea']))] = list(v)
            g.notes.append((repr(Sym.of(env['ea'])), t[1]))
            continue
        m = re.match(r'STVX\(ea\) = (v\d+)', l)
        if m:
            g.stores.append((repr(Sym.of(env['ea'])), list(env[m.group(1)])))
            continue
        try:
            exec(l, env)
        except Exception as e:
            sys.exit(f'aw_skin_soa: cannot follow {l!r}: {e!r}')


FUNC = {'mul': 'Mul', 'add': 'Add', 'sub': 'Sub', 'madd': 'Madd', 'nmsub': 'Nmsub', 'and': 'And', 'or': 'Or',
        'andnot': 'Andnot', 'rsqrte': 'Rsqrte', 'i2f': 'I2f', 'cfux16': 'Cfux16', 'upk0': 'Upk0', 'upk1': 'Upk1',
        'upk2': 'Upk2', 'upk3': 'Upk3', 'pack': 'Pack'}
LEAF = ('k', 'ktab', 'in', 's16', 'wt')


def emit(g, outs, shift):
    order = []
    seen = set()

    def visit(i):
        if i in seen:
            return
        seen.add(i)
        t = g.nodes[i]
        if t[0] not in LEAF:
            for a in t[1:]:
                visit(a)
        order.append(i)
    for _, n in outs:
        visit(n)
    ks, tabs, ins = set(), set(), set()

    def ref(i):
        t = g.nodes[i]
        if t[0] == 'k':
            ks.add(t[1])
            return f'k{t[1]:08X}'
        if t[0] == 'ktab':
            tabs.add(t[1])
            return f't{t[1]:08X}[{t[2]}]'
        if t[0] in ('in', 's16'):
            name = t[1]
            if t[0] == 's16':
                assert name == 'SRC[r3]', name
                return f'sh[{t[2]}]'
            if name == 'SRC[r3]':
                return f'sv[{t[2]}]'
            if name == 'AL(r7)':
                return f'sc[{t[2]}]'
            m = re.fullmatch(r'AL\(\(U16\[r5(?:\+(\w+))?\]>>1\)\+r8(?:\+(\w+))?\)', name) if shift else \
                re.fullmatch(r'AL\(U16\[r5(?:\+(\w+))?\]\+r8(?:\+(\w+))?\)', name)
            assert m, name
            k, r = int(m.group(1) or '0', 0), int(m.group(2) or '0', 0)
            ins.add((k, r))
            return f'q{k}r{r}[{t[2]}]'
        if t[0] == 'wt':
            m = re.fullmatch(r'r5\+(\w+)', t[1])
            return f'wt{int(m.group(1), 0)}'
        return f'n{i}'
    lines = []
    for i in order:
        t = g.nodes[i]
        if t[0] in LEAF:
            continue
        if t[0] == 'undef':
            sys.exit('aw_skin_soa: an output needs a table byte ASSUME does not give')
        lines.append(f'const V n{i} = {FUNC[t[0]]}({", ".join(ref(a) for a in t[1:])});')
    result = {label: ref(n) for label, n in outs}
    return lines, result, sorted(ks), sorted(tabs), sorted(ins)


PRELUDE = r'''// aw-nx (2026-12-01): Advanced Warfare's skinning kernels over four vertices a register.
// GENERATED by tools/aw_skin_soa.py from app/generated/hot/n_825BB460.h (do not edit: the tool's text says what this is,
// what it takes as given and how it is checked; tools/post_codegen.py runs its --check).
#pragma once

#if defined(REX_VMADDFP) && defined(REX_VRSQRTEFP) && defined(REX_VCFUX_N) && defined(REX_BSWAP128)
#define AW_SKIN_NATIVES 1

namespace banjo::hand::awskin {

// aw_skin_native (app/src/cpu/banjo_enhancements.cpp), read once.
bool On();
// The calls and vertices the natives took, and the calls they declined (the 10 s line of banjo_enhancements.cpp).
extern std::atomic<uint64_t> g_calls, g_vertices, g_declined;
}  // namespace banjo::hand::awskin
// aw-nx (2026-12-01, aw_gpu_skin; app/src/cpu/aw_gpu_skin.cpp): a kernel call taken for the GPU (its inputs kept, the
// vertices written by aw_skin_cs when a draw binds them); false: the call is the CPU's.
namespace banjo::awgpuskin {
bool On();
bool Take(uint32_t kind, PPCContext& ctx, uint8_t* base);
}  // namespace banjo::awgpuskin
namespace banjo::hand::awskin {

using V = simde__m128;   // one lane of four vertices
using I = simde__m128i;

[[gnu::always_inline]] inline I Bits(V a) { return simde_mm_castps_si128(a); }
[[gnu::always_inline]] inline V Real(I a) { return simde_mm_castsi128_ps(a); }
[[gnu::always_inline]] inline V Word(uint32_t w) { return Real(simde_mm_set1_epi32(int32_t(w))); }
// The generated code's operations, each as the statement it comes from spells it.
[[gnu::always_inline]] inline V Mul(V a, V b) { return simde_mm_mul_ps(a, b); }
[[gnu::always_inline]] inline V Add(V a, V b) { return simde_mm_add_ps(a, b); }
[[gnu::always_inline]] inline V Sub(V a, V b) { return simde_mm_sub_ps(a, b); }
[[gnu::always_inline]] inline V Madd(V a, V b, V c) { return REX_VMADDFP(a, b, c); }
[[gnu::always_inline]] inline V Nmsub(V a, V b, V c) { return REX_VNMSUBFP(a, b, c); }
[[gnu::always_inline]] inline V And(V a, V b) { return Real(simde_mm_and_si128(Bits(a), Bits(b))); }
[[gnu::always_inline]] inline V Or(V a, V b) { return Real(simde_mm_or_si128(Bits(a), Bits(b))); }
[[gnu::always_inline]] inline V Andnot(V a, V b) { return Real(simde_mm_andnot_si128(Bits(a), Bits(b))); }
[[gnu::always_inline]] inline V Rsqrte(V a) { return REX_VRSQRTEFP(a); }
[[gnu::always_inline]] inline V I2f(V a) { return simde_mm_cvtepi32_ps(Bits(a)); }
[[gnu::always_inline]] inline V Cfux16(V a) { return REX_VCFUX_N(Bits(a), 16); }
// vupkd3d128's 2:10:10:10 fields of a word, as the generated statements: the low field (lane 3) is a NaN at -512.
[[gnu::always_inline]] inline V Upk3(V w) {
  const I t = simde_mm_srai_epi32(simde_mm_slli_epi32(Bits(w), 22), 22);
  const I nan = simde_mm_cmpeq_epi32(t, simde_mm_set1_epi32(-512));
  const I sum = simde_mm_add_epi32(t, simde_mm_set1_epi32(0x40400000));
  return Real(simde_mm_or_si128(simde_mm_and_si128(nan, simde_mm_set1_epi32(0x7FC00000)), simde_mm_andnot_si128(nan, sum)));
}
[[gnu::always_inline]] inline V Upk2(V w) {
  return Real(simde_mm_add_epi32(simde_mm_srai_epi32(simde_mm_slli_epi32(Bits(w), 12), 22), simde_mm_set1_epi32(0x40400000)));
}
[[gnu::always_inline]] inline V Upk1(V w) {
  return Real(simde_mm_add_epi32(simde_mm_srai_epi32(simde_mm_slli_epi32(Bits(w), 2), 22), simde_mm_set1_epi32(0x40400000)));
}
[[gnu::always_inline]] inline V Upk0(V w) {
  return Real(simde_mm_or_si128(simde_mm_srli_epi32(Bits(w), 30), simde_mm_set1_epi32(0x3F800000)));
}
// REX_VPKD3D_2101010 of the lanes (l0: two bits at 30, l1 at 20, l2 at 10, l3 at 0): a lane under its lower bound is
// the bound, one over its upper bound is that bound, any other (a NaN too) itself; then the float's own bits.
[[gnu::always_inline]] inline I Clamped(V x, float lo, float hi) {
  const V l = simde_mm_set1_ps(lo), h = simde_mm_set1_ps(hi);
  const I under = Bits(simde_mm_cmplt_ps(x, l)), over = Bits(simde_mm_cmpgt_ps(x, h));
  const I upper = simde_mm_or_si128(simde_mm_and_si128(over, Bits(h)), simde_mm_andnot_si128(over, Bits(x)));
  return simde_mm_or_si128(simde_mm_and_si128(under, Bits(l)), simde_mm_andnot_si128(under, upper));
}
[[gnu::always_inline]] inline V Pack(V l0, V l1, V l2, V l3) {
  const I ten = simde_mm_set1_epi32(0x3FF);
  const I a = simde_mm_slli_epi32(simde_mm_and_si128(Clamped(l0, kPack2101010_Min2, kPack2101010_Max2), simde_mm_set1_epi32(3)), 30);
  const I b = simde_mm_slli_epi32(simde_mm_and_si128(Clamped(l1, kPack2101010_Min10, kPack2101010_Max10), ten), 20);
  const I c = simde_mm_slli_epi32(simde_mm_and_si128(Clamped(l2, kPack2101010_Min10, kPack2101010_Max10), ten), 10);
  const I d = simde_mm_and_si128(Clamped(l3, kPack2101010_Min10, kPack2101010_Max10), ten);
  return Real(simde_mm_or_si128(simde_mm_or_si128(a, b), simde_mm_or_si128(c, d)));
}
// Four registers (a vertex each) as their lanes, or four lanes as registers: only moves.
[[gnu::always_inline]] inline void Turn(V a, V b, V c, V d, V out[4]) {
  const V t0 = simde_mm_unpacklo_ps(a, b), t1 = simde_mm_unpacklo_ps(c, d);
  const V t2 = simde_mm_unpackhi_ps(a, b), t3 = simde_mm_unpackhi_ps(c, d);
  out[0] = simde_mm_movelh_ps(t0, t1);
  out[1] = simde_mm_movehl_ps(t1, t0);
  out[2] = simde_mm_movelh_ps(t2, t3);
  out[3] = simde_mm_movehl_ps(t3, t2);
}
// lvx: the 16 bytes at an address rounded down, as the generated code's register.
[[gnu::always_inline]] inline V Lvx(uint8_t* base, uint32_t a) {
  return Real(REX_BSWAP128(simde_mm_load_si128(reinterpret_cast<const simde__m128i*>(::banjo::hot::Raw(base, a & ~0xFu)))));
}
[[gnu::always_inline]] inline V Lvu(const uint8_t* p) {
  return Real(REX_BSWAP128(simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(p))));
}
[[gnu::always_inline]] inline void Lanes(V v, V out[4]) {
  const I b = Bits(v);
  out[0] = Real(simde_mm_shuffle_epi32(b, 0x00));
  out[1] = Real(simde_mm_shuffle_epi32(b, 0x55));
  out[2] = Real(simde_mm_shuffle_epi32(b, 0xAA));
  out[3] = Real(simde_mm_shuffle_epi32(b, 0xFF));
}
[[gnu::always_inline]] inline uint32_t Be16(const uint8_t* p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return __builtin_bswap16(v);
}
[[gnu::always_inline]] inline bool Apart(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) {
  return a + an <= b || b + bn <= a;
}
// A permute control's bytes [from, from + n) select (after the instruction's & 0x1F) first, first + 1, ...
[[gnu::always_inline]] inline bool Selects(uint8_t* base, uint32_t table, uint32_t from, uint32_t n, uint32_t first) {
  const uint8_t* t = ::banjo::hot::Raw(base, table);
  for (uint32_t k = 0; k < n; ++k)
    if ((t[from + k] & 0x1Fu) != first + k) return false;
  return true;
}
[[gnu::always_inline]] inline bool WeightTable(uint8_t* base) {
  const uint8_t* t = ::banjo::hot::Raw(base, 0x%(weight)08Xu);
  for (uint32_t w = 0; w < 16; w += 4)
    if (!(t[w] & 0x10u) || !(t[w + 1] & 0x10u) || (t[w + 2] & 0x1Fu) != 0 || (t[w + 3] & 0x1Fu) != 1) return false;
  return true;
}
// What every kernel needs of a call: a count the copy's loop takes as it is, the stores aligned, the blend data even,
// no 32-bit wrap, and what is written apart from everything read (the bones' table is a 16-bit offset wide).
[[gnu::always_inline]] inline bool Usable(uint32_t src, uint32_t stride, uint32_t blend, uint32_t blend_bytes,
                                          uint32_t count, uint32_t verts, uint32_t scale, uint32_t bones, uint32_t out,
                                          uint32_t sp) {
  if (count == 0 || count > 0x8000u || stride > 0x400u || (out & 15u) || (blend & 1u) || bones < 16u || sp < 256u)
    return false;
  const uint64_t o = out, on = uint64_t(verts) * 24, sn = uint64_t(stride) * (verts - 1) + 16,
                 bn = uint64_t(blend_bytes) * verts + 16;
  const uint64_t top = 0x100000000ull;
  if (o + on > top || src + sn > top || blend + bn > top || uint64_t(bones) + 0x10060u > top) return false;
  return Apart(o, on, src, sn) && Apart(o, on, blend, bn) && Apart(o, on, bones - 16u, 0x10070u) &&
         Apart(o, on, scale, 16) && Apart(o, on, sp - 160u, 32) && Apart(o, on, 0x843A3000u, 0x1000u) &&
         Apart(o, on, 0x%(weight)08Xu, 16);
}

'''

KERNEL = r'''// sub_%(name)s: %(bones)d bone(s) a vertex, %(ops)d lane operations for four vertices.
template <class S>
[[gnu::noinline]] bool Skin_%(name)s(PPCContext& __restrict ctx, uint8_t* base, [[maybe_unused]] S& s) {
  const uint32_t src = ctx.r3.u32, stride = ctx.r4.u32, blend = ctx.r5.u32, count = ctx.r6.u32;
  const uint32_t scale = ctx.r7.u32 & ~0xFu, bones = ctx.r8.u32, out = ctx.r9.u32, sp = ctx.r1.u32;
  const uint32_t verts = %(verts)s;
  if (!Usable(src, stride, blend, %(bs)du, count, verts, scale, bones, out, sp)%(tables)s) {
    g_declined.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  ctx.fpscr.enableFlushMode();
%(stack)s%(consts)s
  for (uint32_t i = 0; i < verts; i += 4) {
    const uint32_t n = verts - i < 4u ? verts - i : 4u;   // 4, or 2 at the end: the pair again in the upper half
    const uint32_t vi[4] = {i, i + 1, n == 4 ? i + 2 : i, n == 4 ? i + 3 : i + 1};
    const uint8_t* const vp[4] = {::banjo::hot::Raw(base, src + vi[0] * stride), ::banjo::hot::Raw(base, src + vi[1] * stride),
                                  ::banjo::hot::Raw(base, src + vi[2] * stride), ::banjo::hot::Raw(base, src + vi[3] * stride)};
    const uint8_t* const bp[4] = {::banjo::hot::Raw(base, blend + vi[0] * %(bs)du), ::banjo::hot::Raw(base, blend + vi[1] * %(bs)du),
                                  ::banjo::hot::Raw(base, blend + vi[2] * %(bs)du), ::banjo::hot::Raw(base, blend + vi[3] * %(bs)du)};
    V sv[4];   // the vertex's first 16 bytes: lane 0 its word 3, lane 1 its word 2, lanes 2 and 3 its four shorts
    Turn(Lvu(vp[0]), Lvu(vp[1]), Lvu(vp[2]), Lvu(vp[3]), sv);
    [[maybe_unused]] const V sh[4] = {Real(simde_mm_srai_epi32(simde_mm_slli_epi32(Bits(sv[2]), 16), 16)),
                                      Real(simde_mm_srai_epi32(Bits(sv[2]), 16)),
                                      Real(simde_mm_srai_epi32(simde_mm_slli_epi32(Bits(sv[3]), 16), 16)),
                                      Real(simde_mm_srai_epi32(Bits(sv[3]), 16))};
%(gather)s
%(body)s
    V rows[4];
    Turn(%(W)s, %(Z)s, %(Y)s, %(X)s, rows);
    const I pl = simde_mm_unpacklo_epi32(Bits(%(P1)s), Bits(%(P0)s)), ph = simde_mm_unpackhi_epi32(Bits(%(P1)s), Bits(%(P0)s));
    const uint64_t pk[4] = {uint64_t(simde_mm_cvtsi128_si64(pl)), uint64_t(simde_mm_cvtsi128_si64(simde_mm_unpackhi_epi64(pl, pl))),
                            uint64_t(simde_mm_cvtsi128_si64(ph)), uint64_t(simde_mm_cvtsi128_si64(simde_mm_unpackhi_epi64(ph, ph)))};
    for (uint32_t k = 0; k < n; ++k) {
      const uint32_t o = out + (i + k) * 24u;
      if (!s.Note(o, 24)) return true;
      uint8_t* const p = ::banjo::hot::Raw(base, o);
      simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(p), REX_BSWAP128(Bits(rows[k])));
      const uint64_t words = __builtin_bswap64(pk[k]);
      std::memcpy(p + 16, &words, 8);
    }
    ::banjo::hot::Card(base, out + i * 24u, n * 24u);
  }
  g_calls.fetch_add(1, std::memory_order_relaxed);
  g_vertices.fetch_add(verts, std::memory_order_relaxed);
  return true;
}

'''

TAIL = r'''}  // namespace banjo::hand::awskin

%(natives)s
#endif  // the generated code's vector macros
'''

NATIVE = r'''namespace banjo::hand::n_%(name)s {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext& __restrict ctx, uint8_t* base, S& s) {
  if (::banjo::awgpuskin::On() && ::banjo::awgpuskin::Take(%(kind)du, ctx, base)) return true;
  return ::banjo::hand::awskin::On() && ::banjo::hand::awskin::Skin_%(name)s(ctx, base, s);
}
}  // namespace banjo::hand::n_%(name)s
'''

# aw-nx (2026-12-01, aw_gpu_skin): the same lane operations for one vertex, in text both HLSL and C++ read
# (app/src/renut_engine/gpu/shaders/host/aw_skin_kernels.hlsli: aw_skin_cs.hlsl includes it, and tools/test_aw_skin.cpp
# compares it with the natives). Every value is its 32 bits (uint): a float only inside an operation, so a mask or a
# packed word never passes through a float register of the GPU. The includer gives AwSkinIn, AwSkinOut, AwBone (a lane
# of the 16 bytes lvx reads at a bone's row), AwWeight (a 16-bit weight of the vertex's blend record) and the Aw*
# operations.
SHADER = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu', 'shaders', 'host', 'aw_skin_kernels.hlsli')
SHADER_HEAD = '''// aw-nx (2026-12-01, aw_gpu_skin): Advanced Warfare's four skinning kernels for one vertex.
// GENERATED by tools/aw_skin_soa.py from app/generated/hot/n_825BB460.h (do not edit; --check compares it too).
// The lane operations of app/src/cpu/hot/aw_skin_natives.h in the same order, each value as its 32 bits.
'''
SHADER_TABLES = {0x843A35A0: 'ta', 0x843A3A40: 'tb'}


def shader_kernel(index, shift, lines, result, tabs, ins, weights):
    assert all(t in SHADER_TABLES for t in tabs), tabs

    def operand(a):
        m = re.fullmatch(r'k([0-9A-F]{8})', a)
        if m:
            return f'0x{m.group(1)}u'
        m = re.fullmatch(r't([0-9A-F]{8})\[(\d)\]', a)
        if m:
            return f'i.{SHADER_TABLES[int(m.group(1), 16)]}{m.group(2)}'
        m = re.fullmatch(r'(sv|sh|sc)\[(\d)\]', a)
        if m:
            return f'i.{m.group(1)}{m.group(2)}'
        m = re.fullmatch(r'(q\d+r\d+)\[(\d)\]', a)
        if m:
            return f'{m.group(1)}_{m.group(2)}'
        assert re.fullmatch(r'n\d+|wt\d+', a), a
        return a
    body = []
    used = set()
    for l in lines:
        m = re.fullmatch(r'const V (n\d+) = (\w+)\((.*)\);', l)
        args = [operand(a) for a in m.group(3).split(', ')]
        used.update(a for a in args if a.startswith('q'))
        body.append(f'    const uint {m.group(1)} = Aw{m.group(2)}({", ".join(args)});')
    loads = []
    for k, r in ins:
        for lane in range(4):
            if f'q{k}r{r}_{lane}' in used:
                loads.append(f'    const uint q{k}r{r}_{lane} = AwBone(i, {k}, {shift}, {r}, {lane});')
    for w in weights:
        loads.append(f'    const uint wt{w} = AwWeight(i, {w});')
    outs = ''.join(f'    o.{f} = {operand(result[n])};\n' for f, n in
                   (('x', 'X'), ('y', 'Y'), ('z', 'Z'), ('w', 'W'), ('p0', 'P0'), ('p1', 'P1')))
    return (f'AwSkinOut AwSkin{index}(AwSkinIn i)\n{{\n' + '\n'.join(loads + body) +
            f'\n    AwSkinOut o;\n{outs}    return o;\n}}\n')


def build():
    image = open(IMAGE, 'rb').read()
    text = PRELUDE % {'weight': WEIGHT_TABLE}
    natives = []
    shader = SHADER_HEAD
    for name, bones, shift, rows, weights, bs, stack, verts in KERNELS:
        g = Graph(image)
        env = environment(g)
        setup, body = kernel_lines(name)
        run(g, env, setup, True)
        run(g, env, body, False)
        assert len(g.stores) == 3 and [s[0] for s in g.stores] == ['AL(r9)', 'AL(r9+0x10)', 'AL(r9+0x20)'], g.stores
        got = sorted((int(a.split('-')[1][:-1], 0), t) for a, t in g.notes)
        assert got == sorted(stack), (name, g.notes)
        v0, v1 = g.stores[0][1], g.stores[1][1]
        outs = [('X', v0[3]), ('Y', v0[2]), ('Z', v0[1]), ('W', v0[0]), ('P0', v1[3]), ('P1', v1[2])]
        lines, result, ks, tabs, ins = emit(g, outs, shift)
        assert sorted({k for k, _ in ins}) == bones and sorted({r for _, r in ins}) == rows, (name, ins)
        checks = ''
        used = {t for t in ASSUME}   # the pair's second vertex goes through all of them
        if name == '825B9928':
            checks += ' ||\n      !Selects(base, 0x843A3730u, 0, 12, 0) || !Selects(base, 0x843A3730u, 12, 4, 0x1C)'
        checks += ' ||\n      !Selects(base, 0x843A3640u, 8, 8, 0x10) || !Selects(base, 0x843A3840u, 0, 8, 8)'
        if weights:
            checks += ' || !WeightTable(base)'
        st = ''
        for off, table in sorted(stack, reverse=True):
            st += (f'  {{  // the copy of a permute control the kernel keeps under its stack pointer\n'
                   f'    const uint32_t a = (sp - {off}u) & ~0xFu;\n'
                   f'    if (!s.Note(a, 16)) return true;\n'
                   f'    std::memcpy(::banjo::hot::Raw(base, a), ::banjo::hot::Raw(base, 0x{table:08X}u), 16);\n  }}\n')
        consts = ''.join(f'  const V k{k:08X} = Word(0x{k:08X}u);\n' for k in ks)
        for t in tabs:
            consts += f'  V t{t:08X}[4];\n  Lanes(Lvx(base, 0x{t:08X}u), t{t:08X});\n'
        consts += '  [[maybe_unused]] V sc[4];\n  Lanes(Lvx(base, scale), sc);'
        gather = ''
        for k in bones:
            gather += (f'    const uint32_t a{k}[4] = {{bones + (Be16(bp[0] + {k}) >> {shift}), bones + (Be16(bp[1] + {k}) >> {shift}), '
                       f'bones + (Be16(bp[2] + {k}) >> {shift}), bones + (Be16(bp[3] + {k}) >> {shift})}};\n')
            for r in rows:
                gather += (f'    V q{k}r{r}[4];\n    Turn(Lvx(base, a{k}[0] + {r}u), Lvx(base, a{k}[1] + {r}u), '
                           f'Lvx(base, a{k}[2] + {r}u), Lvx(base, a{k}[3] + {r}u), q{k}r{r});\n')
        for w in weights:
            gather += (f'    const V wt{w} = Real(simde_mm_set_epi32(int(Be16(bp[3] + {w})), int(Be16(bp[2] + {w})), '
                       f'int(Be16(bp[1] + {w})), int(Be16(bp[0] + {w}))));\n')
        text += KERNEL % dict(name=name, bones=len(bones), ops=len(lines), verts=verts, bs=bs, tables=checks, stack=st,
                              consts=consts, gather=gather.rstrip('\n'), body='\n'.join('    ' + l for l in lines),
                              **result)
        natives.append(NATIVE % {'name': name, 'kind': len(natives)})
        shader += '\n' + shader_kernel(len(natives), shift, lines, result, tabs, ins, weights)
    return text + TAIL % {'natives': '\n'.join(natives)}, shader


def main():
    text, shader = build()
    if '--check' in sys.argv:
        for path, want in ((OUT, text), (SHADER, shader)):
            on_disk = open(path, encoding='utf-8').read() if os.path.isfile(path) else ''
            if on_disk != want:
                sys.exit(f'aw_skin_soa: {os.path.relpath(path, ROOT)} is not what the kernels\' statements give now '
                         '(run python tools/aw_skin_soa.py and the test)')
        print('aw_skin_soa: the header and the shader kernels are current')
        return
    for path, want in ((OUT, text), (SHADER, shader)):
        open(path, 'w', encoding='utf-8', newline='\n').write(want)
        print(f'aw_skin_soa: wrote {path} ({len(want.splitlines())} lines)')


if __name__ == '__main__':
    main()
