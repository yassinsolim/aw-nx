#!/usr/bin/env python3
"""aw-nx (2026-11-30): lvlx + lvrx + vor, the 360 compiler's unaligned vector load, as one 16-byte load.

The XDK compiler loads an unaligned vector (a float3 or float4 at any address) with three instructions:
    lvlx  vL, 0, rA        temp.u32 = A;  vL = REX_SHUFFLE_TABLE(load(block of temp), &VectorMaskL[(temp & 0xF) * 16])
    lvrx  vR, r16, rA      temp.u32 = B;  vR = temp & 0xF ? REX_SHUFFLE_TABLE(load(block of temp), &VectorMaskR[...]) : zero
    vor   vD, vL, vR       vD = vL | vR
with B = A + 16. On the host that is two aligned loads, two mask-row loads, two table lookups, a test with a branch
and an OR; Advanced Warfare has it in the skinning (sub_825B9928 / 9BD8 / A7E8 / AD60: once a vertex), the culling
(sub_8259B330: twice a cell) and wherever a float3 is read. When B - A == 16 the OR is the 16 bytes A .. A + 15 in
guest order, read whole (rex::ppc::LoadVectorUnaligned, sdk/include/rex/ppc/vec_batch1.h): one load and the byte
reversal. The vor statement becomes
    vD = REX_LVLRX_OR(A, B);
which tests B - A == 16 where it runs (the compiler folds the test where it knows the index register is 16) and is
the two table lookups and the OR otherwise; the lvlx and lvrx statements become comments.

Conditions, each proven on the text of the function:
- vL and vR are the function's own locals (vN, not ctx.vN); no statement between either load and the vor names
  them, and after the vor the first statement naming either, on every path, writes all of it (the control-flow
  walk of tools/vec_dp_merge.py; a local dies at a return). So nothing but the vor reads the lvlx or lvrx value,
  loops included, and leaving the two registers unwritten is unobservable. vD is neither of them.
- The lvlx, the lvrx and the vor are in one straight stretch whose other statements are register assignments, vector
  register stores, prefetches, compares and flush-mode checks only: no label, branch, call, block, guest store,
  compare-and-swap or barrier. So the guest memory the vor now reads is what the two loads read.
- No statement between either load and the vor assigns a register its address expression (A, B) names, so A and B
  have at the vor the values they had at the loads. The `temp.u32 = A;` lines stay as they are.
The fused load reads only bytes the two block loads read (A .. A + 15 lies in the blocks of A and of A + 16), never
wraps (A <= 0xFFFFFFF0) and stays in one host view (REX_PHYS_HOST_OFFSET of A and A + 15 equal). Exact by
construction; the app's forms self-check compares the fused form with the generator's at every alignment on the
device (banjo_forms_selfcheck.cpp, "LvlrxOr"). Before tools/localize_native.py, so the copies take the same form.
REX_LVLRX_SPLIT (compile time): the two table lookups and the OR.

  python tools/vec_lvlrx_load.py --gen app/generated [--check]
Idempotent: a rewritten vor no longer matches.
"""
import argparse
import collections
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import vec_dp_merge  # noqa: E402  (Func: a function's control-flow graph and the liveness of a local vN)

TEMP = re.compile(r'^\s*temp\.u32 = (?P<e>[^;]+);\s*$')
LVLX = re.compile(r'^(?P<ind>\s*)simde_mm_store_si128\(\(simde__m128i\*\)(?P<v>v\d+)\.u8, REX_SHUFFLE_TABLE\('
                  r'simde_mm_load_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(temp\.u32 & ~0xF\)\), '
                  r'&VectorMaskL\[\(temp\.u32 & 0xF\) \* 16\]\)\);\s*$')
LVRX = re.compile(r'^(?P<ind>\s*)simde_mm_store_si128\(\(simde__m128i\*\)(?P<v>v\d+)\.u8, temp\.u32 & 0xF \? '
                  r'REX_SHUFFLE_TABLE\(simde_mm_load_si128\(\(simde__m128i\*\)REX_RAW_ADDR\(temp\.u32 & ~0xF\)\), '
                  r'&VectorMaskR\[\(temp\.u32 & 0xF\) \* 16\]\) : simde_mm_setzero_si128\(\)\);\s*$')
VOR = re.compile(r'^(?P<ind>\s*)simde_mm_store_si128\(\(simde__m128i\*\)(?P<d>(?:ctx\.|l_)?v\d+)\.u8, simde_mm_or_si128\('
                 r'simde_mm_load_si128\(\(simde__m128i\*\)(?P<a>v\d+)\.u8\), '
                 r'simde_mm_load_si128\(\(simde__m128i\*\)(?P<b>v\d+)\.u8\)\)\);\s*$')
# The statements a stretch may hold between the loads and the vor: an assignment to a register (or the generator's
# scratch), a store into a vector register, a prefetch, a compare, a flush-mode check.
REG = r'(?:ctx\.|l_)?(?:[rfv]\d+|r1l|ll_\w+|ctr|xer|cr\d|temp|vTemp|ea)'
ASSIGN = re.compile(r'^\s*(?P<lhs>' + REG + r')(?:\.\w+)?(?:\[\d+\])? [-+|&^]?= [^;]*;\s*$')
VSTORE = re.compile(r'^\s*simde_mm_store_(?:ps|si128)\((?:\(simde__m128i\*\))?(?P<lhs>(?:ctx\.|l_)?v\d+)\.\w+, .*\);\s*$')
OTHER_OK = re.compile(r'^\s*(?:REX_PREFETCH\([^;]*\);|cr\d\.compare<\w+>\([^;]*\);|ctx\.fpscr\.(?:enable|disable)FlushMode\(\);|'
                      r'REX_FLUSH_(?:HOIST_)?KNOWN_(?:ON|OFF)\(\);)\s*$')
# Never in such a statement, whatever its shape: anything that writes guest memory, calls or orders.
FORBIDDEN = re.compile(r'STORE|REX_CARD|REX_GUEST|REX_STV|REX_DCBZ|memset|memcpy|memmove|\bsub_[0-9A-Fa-f]{8}\b|__imp__|'
                       r'\(ctx, base|REX_CALL|PPC_CALL|reserved|atomic|goto|return|\bif\b|[{}]|REX_LOOP|setjmp|longjmp')
ADDR_REG = re.compile(r'(?<![\w.])((?:ctx\.|l_)?(?:r\d+|r1l|ll_\w+))\.')

MARKER = '// rexglue ports: lvlx + lvrx + vor as one unaligned load (tools/vec_lvlrx_load.py)'
END = '// (end of the macros of tools/vec_lvlrx_load.py)\n'
MACROS = MARKER + '''
#ifndef REX_LVLRX_OR
#include <rex/ppc/vec_batch1.h>
[[gnu::always_inline]] static inline simde__m128i RexLvlrxSplit(uint8_t* base, u32 a, u32 b) noexcept {
  const simde__m128i l = REX_SHUFFLE_TABLE(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(a & ~0xF)),
                                           &VectorMaskL[(a & 0xF) * 16]);
  const simde__m128i r = b & 0xF ? REX_SHUFFLE_TABLE(simde_mm_load_si128((simde__m128i*)REX_RAW_ADDR(b & ~0xF)),
                                                     &VectorMaskR[(b & 0xF) * 16])
                                 : simde_mm_setzero_si128();
  return simde_mm_or_si128(l, r);
}
[[gnu::always_inline]] static inline simde__m128i RexLvlrxOr(uint8_t* base, u32 a, u32 b) noexcept {
#if !defined(REX_LVLRX_SPLIT)
  if (b - a == 16u && a <= 0xFFFFFFF0u && REX_PHYS_HOST_OFFSET(a) == REX_PHYS_HOST_OFFSET(a + 15u)) [[likely]]
    return rex::ppc::LoadVectorUnaligned((const uint8_t*)REX_RAW_ADDR(a));
#endif
  return RexLvlrxSplit(base, a, b);
}
#define REX_LVLRX_OR(a, b) RexLvlrxOr(base, (u32)(a), (u32)(b))
#endif  // REX_LVLRX_OR
''' + END


def is_comment(line):
    return line.lstrip().startswith('//')


def lhs_of(line):
    """The register a plain statement assigns, '' for one that assigns none, None for a statement the stretch may
    not hold."""
    if FORBIDDEN.search(line):
        return None
    m = ASSIGN.match(line) or VSTORE.match(line)
    if m:
        return m.group('lhs')
    if OTHER_OK.match(line):
        return ''
    return None


def find_triples(lines, stmt):
    """Every vor whose operands are an lvlx and an lvrx of the same stretch: (vor, lvlx, lvrx, A, B)."""
    pos = {s: k for k, s in enumerate(stmt)}
    out = []
    for i in stmt:
        m = VOR.match(lines[i])
        if not m or m.group('d') in (m.group('a'), m.group('b')) or m.group('a') == m.group('b'):
            continue
        want = {m.group('a'), m.group('b')}
        found = {}        # register -> (kind, line, address expression)
        assigned = set()  # registers assigned between the line walked to and the vor
        ok = True
        k = pos[i] - 1
        while k >= 0 and len(found) < 2:
            q = stmt[k]
            l = lines[q]
            ml, mr = LVLX.match(l), LVRX.match(l)
            mv = ml or mr
            if mv and mv.group('v') in want and mv.group('v') not in found:
                t = TEMP.match(lines[stmt[k - 1]]) if k > 0 else None
                if not t or FORBIDDEN.search(t.group('e')):
                    ok = False
                    break
                e = t.group('e').strip()
                # registers (their 32-bit fields), integer constants, + and - only: nothing else can change it
                pure = re.fullmatch(r'[\s()+\-]*(?:(?:0x[0-9A-Fa-f]+|\d+|' + ADDR_REG.pattern[:-2] + r'\.[us]32)[\s()+\-]*)+', e)
                if not pure or any(r in assigned for r in ADDR_REG.findall(e)):
                    ok = False
                    break
                found[mv.group('v')] = ('L' if ml else 'R', q, e)
                k -= 2  # the temp line is this load's own
                continue
            lhs = lhs_of(l)
            if lhs is None or any(re.search(r'(?<![\w.])' + w + r'\.', l) for w in want):
                ok = False  # the stretch ends, or another statement names an operand (reads or writes it)
                break
            if lhs:
                assigned.add(lhs)
            k -= 1
        if not ok or len(found) < 2:
            continue
        kinds = {v[0]: (reg, v[1], v[2]) for reg, v in found.items()}
        if set(kinds) != {'L', 'R'}:
            continue
        out.append((i, kinds['L'], kinds['R']))
    return out


def transform_function(lines):
    """lines: one function. Returns (sites done, triples left)."""
    stmt = [i for i, l in enumerate(lines) if l.strip() and not is_comment(l)]
    triples = find_triples(lines, stmt)
    if not triples:
        return 0, 0
    # The loads' registers after the vor, on the text as it is before any rewrite: the first statement naming either
    # on every path writes all of it (tools/vec_dp_merge.py's walk over labels, gotos, switches and returns; a
    # construct it does not follow counts as a read). A whole write the walk stops at may be another triple's load,
    # which its own rewrite takes out: that load's value was read by its own vor only, so no read is left open.
    f = vec_dp_merge.Func(lines)
    used = collections.Counter(q for _, (_, ql, _), (_, qr, _) in triples for q in (ql, qr))
    accepted = [t for t in triples
                if used[t[1][1]] == 1 and used[t[2][1]] == 1  # a load feeding two vors stays as it is
                and not f.live_after(t[0], t[1][0]) and not f.live_after(t[0], t[2][0])]
    for i, (vl, ql, a), (vr, qr, b) in accepted:
        m = VOR.match(lines[i])
        ind = m.group('ind')
        for q, v in ((ql, vl), (qr, vr)):
            lines[q] = f'{ind}// (tools/vec_lvlrx_load.py: the load into {v} folded into the vor below) {lines[q].strip()}'
        lines[i] = f'{ind}simde_mm_store_si128((simde__m128i*){m.group("d")}.u8, REX_LVLRX_OR({a}, {b}));'
    return len(accepted), len(triples) - len(accepted)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', required=True, help='generated folder (*_recomp.N.cpp and *_pch.h)')
    ap.add_argument('--check', action='store_true', help='count only, write nothing')
    a = ap.parse_args()
    total = left = changed = already = 0
    for path in sorted(glob.glob(os.path.join(a.gen, '*_recomp.*.cpp'))):
        text = open(path, encoding='utf-8').read()
        already += text.count('REX_LVLRX_OR(')
        if 'VectorMaskR[' not in text:
            continue
        lines = text.split('\n')
        start = None
        for k, l in enumerate(lines):
            if start is None:
                if l and not l[0].isspace() and l.rstrip().endswith('{') and not l.startswith('}'):
                    start = k
            elif l == '}':
                body = lines[start:k + 1]
                n_done, n_left = transform_function(body)
                if n_done:
                    lines[start:k + 1] = body
                total += n_done
                left += n_left
                start = None
        new = '\n'.join(lines)
        if new != text:
            changed += 1
            if not a.check:
                open(path, 'w', encoding='utf-8', newline='\n').write(new)
    pchs = glob.glob(os.path.join(a.gen, '*_pch.h'))
    if len(pchs) != 1:
        sys.exit('ERROR (post-codegen patch): vec_lvlrx_load: no single *_pch.h in %s' % a.gen)
    text = open(pchs[0], encoding='utf-8').read()
    if MACROS not in text and not a.check:
        anchor = '#define REX_LOAD_U8(x)'
        if MARKER in text:
            start = text.index(MARKER)
            text = text[:start] + MACROS + text[text.index(END, start) + len(END):]
        elif anchor in text:
            text = text.replace(anchor, MACROS + anchor, 1)
        else:
            sys.exit('ERROR (post-codegen patch): vec_lvlrx_load: no REX_LOAD_U8 in %s' % pchs[0])
        open(pchs[0], 'w', encoding='utf-8', newline='\n').write(text)
    print('vec_lvlrx_load%s: %d lvlx + lvrx + vor triples as one unaligned load; %d left (a register of theirs may be '
          'read again); %d files; %d already in that form' % (' (check only)' if a.check else '', total, left, changed, already))


if __name__ == '__main__':
    main()
