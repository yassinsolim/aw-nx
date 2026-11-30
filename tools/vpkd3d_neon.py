#!/usr/bin/env python3
"""aw-nx (2026-11-30): vpkd3d128 type 2 (four floats to one 2:10:10:10 word) as NEON (post-codegen step, before
tools/localize_native.py so the copies get it too; the same place as tools/vupkd3d_neon.py).

The generator writes it lane by lane (sdk/src/codegen/builders/vector.cpp):
    vTemp.u32[0] = 0;
    temp.f32 = S.f32[3] < kPack2101010_Min10 ? kPack2101010_Min10 : (S.f32[3] > kPack2101010_Max10 ? ... : S.f32[3]);
    vTemp.u32[0] = temp.u32 & 0x3FF;
    ... lanes 2 and 1 shifted by 10 and 20, lane 0 against Min2 / Max2 as (temp.u32 & 0x3) << 30
    D.u32[N] = vTemp.u32[0];
which GCC builds as eight scalar compares, four of them with a branch, and four moves to the general registers: in
Advanced Warfare's skinning (sub_825BB460 with sub_825B9BD8 inside it, 12 packs a vertex) `fcmpe` alone was 931 of the
function's samples in the console profile (r9-final-2), the second most after its loads.

The nine lines after the first become REX_VPKD3D_2101010(vTemp, temp, S): on AArch64 two vector compares and two
selects (the same "below the low bound, else above the high bound, else itself" per lane, so a NaN passes as it did),
one mask, one shift by lane and an OR across the lanes. Bit-exact: vTemp.u32[0] is the packed word and temp the
clamped lane 0, as the old lines left them. Elsewhere, or with REX_VPKD3D_LANES, the macro is those lines. The line
`D.u32[N] = vTemp.u32[0];` stays. tools/test_vpkd3d_neon.cpp compares the two forms.

  python tools/vpkd3d_neon.py --gen app/generated [--check] [--restore]
Idempotent: the rewritten lines no longer match; --restore writes the lane lines back.
"""
import argparse
import glob
import os
import re
import sys


def clamp(lane, bound, first=False):
    """One lane's clamp line; the source register is group 2 (captured at its first use, in the first line)."""
    v = r'\2\.f32\[%d\]' % lane
    v1 = r'([\w.]+)\.f32\[%d\]' % lane if first else v
    return (r'\1temp\.f32 = %s < kPack2101010_Min%s \? kPack2101010_Min%s : \(%s > kPack2101010_Max%s \? '
            r'kPack2101010_Max%s : %s\);\n' % (v1, bound, bound, v, bound, bound, v))


LANES = re.compile(r'^(\t+)vTemp\.u32\[0\] = 0;\n'
                   + clamp(3, '10', True) + r'\1vTemp\.u32\[0\] = temp\.u32 & 0x3FF;\n'
                   + clamp(2, '10') + r'\1vTemp\.u32\[0\] \|= \(temp\.u32 & 0x3FF\) << 10;\n'
                   + clamp(1, '10') + r'\1vTemp\.u32\[0\] \|= \(temp\.u32 & 0x3FF\) << 20;\n'
                   + clamp(0, '2') + r'\1vTemp\.u32\[0\] \|= \(temp\.u32 & 0x3\) << 30;\n', re.M)
MACRO_USE = re.compile(r'^(\t+)REX_VPKD3D_2101010\(vTemp, temp, ([\w.]+)\);\n', re.M)


def lane_lines(tabs, src):
    def c(lane, bound):
        v = '%s.f32[%d]' % (src, lane)
        return ('%stemp.f32 = %s < kPack2101010_Min%s ? kPack2101010_Min%s : (%s > kPack2101010_Max%s ? '
                'kPack2101010_Max%s : %s);\n' % (tabs, v, bound, bound, v, bound, bound, v))
    return ('%svTemp.u32[0] = 0;\n' % tabs + c(3, '10') + '%svTemp.u32[0] = temp.u32 & 0x3FF;\n' % tabs
            + c(2, '10') + '%svTemp.u32[0] |= (temp.u32 & 0x3FF) << 10;\n' % tabs
            + c(1, '10') + '%svTemp.u32[0] |= (temp.u32 & 0x3FF) << 20;\n' % tabs
            + c(0, '2') + '%svTemp.u32[0] |= (temp.u32 & 0x3) << 30;\n' % tabs)


MARKER = '// rexglue ports: vpkd3d128 type 2 as vector compares and one OR across the lanes (tools/vpkd3d_neon.py)'
END = '// (end of tools/vpkd3d_neon.py)\n'
MACROS = MARKER + '''
#ifndef REX_VPKD3D_2101010
#if (defined(__aarch64__) || defined(_M_ARM64)) && !defined(REX_VPKD3D_LANES)
#include <arm_neon.h>
#define REX_VPKD3D_2101010(dst, tmp, src)                                                                         \\
  do {                                                                                                            \\
    const float32x4_t rex_vpk_lo_ = {kPack2101010_Min2, kPack2101010_Min10, kPack2101010_Min10, kPack2101010_Min10}; \\
    const float32x4_t rex_vpk_hi_ = {kPack2101010_Max2, kPack2101010_Max10, kPack2101010_Max10, kPack2101010_Max10}; \\
    const uint32x4_t rex_vpk_mask_ = {0x3u, 0x3FFu, 0x3FFu, 0x3FFu};                                              \\
    const int32x4_t rex_vpk_shift_ = {30, 20, 10, 0};                                                             \\
    const float32x4_t rex_vpk_x_ = vld1q_f32((src).f32);                                                          \\
    const uint32x4_t rex_vpk_c_ = vreinterpretq_u32_f32(vbslq_f32(                                                \\
        vcltq_f32(rex_vpk_x_, rex_vpk_lo_), rex_vpk_lo_,                                                          \\
        vbslq_f32(vcgtq_f32(rex_vpk_x_, rex_vpk_hi_), rex_vpk_hi_, rex_vpk_x_)));                                 \\
    const uint32x4_t rex_vpk_b_ = vshlq_u32(vandq_u32(rex_vpk_c_, rex_vpk_mask_), rex_vpk_shift_);                \\
    const uint32x2_t rex_vpk_o_ = vorr_u32(vget_low_u32(rex_vpk_b_), vget_high_u32(rex_vpk_b_));                  \\
    (tmp).u32 = vgetq_lane_u32(rex_vpk_c_, 0);                                                                    \\
    (dst).u32[0] = vget_lane_u32(rex_vpk_o_, 0) | vget_lane_u32(rex_vpk_o_, 1);                                   \\
  } while (0)
#else
#define REX_VPKD3D_2101010_CLAMP(v, bound) \\
  ((v) < kPack2101010_Min##bound ? kPack2101010_Min##bound : ((v) > kPack2101010_Max##bound ? kPack2101010_Max##bound : (v)))
#define REX_VPKD3D_2101010(dst, tmp, src)                          \\
  do {                                                             \\
    (dst).u32[0] = 0;                                              \\
    (tmp).f32 = REX_VPKD3D_2101010_CLAMP((src).f32[3], 10);        \\
    (dst).u32[0] = (tmp).u32 & 0x3FF;                              \\
    (tmp).f32 = REX_VPKD3D_2101010_CLAMP((src).f32[2], 10);        \\
    (dst).u32[0] |= ((tmp).u32 & 0x3FF) << 10;                     \\
    (tmp).f32 = REX_VPKD3D_2101010_CLAMP((src).f32[1], 10);        \\
    (dst).u32[0] |= ((tmp).u32 & 0x3FF) << 20;                     \\
    (tmp).f32 = REX_VPKD3D_2101010_CLAMP((src).f32[0], 2);         \\
    (dst).u32[0] |= ((tmp).u32 & 0x3) << 30;                       \\
  } while (0)
#endif
#endif
''' + END
ANCHOR = '#define REX_LOAD_U8(x)'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen')
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--macros', help='write the macros alone to this file (tools/test_vpkd3d_neon.cpp includes it)')
    a = ap.parse_args()
    if a.macros:
        open(a.macros, 'w', encoding='utf-8', newline='\n').write(MACROS)
        return
    if not a.gen:
        ap.error('--gen or --macros')
    pchs = glob.glob(os.path.join(a.gen, '*_pch.h'))
    if len(pchs) != 1:
        sys.exit('ERROR (post-codegen patch): vpkd3d_neon: no single *_pch.h in %s' % a.gen)
    files = sorted(glob.glob(os.path.join(a.gen, '*_recomp.*.cpp')))
    found = changed = 0
    for path in files:
        text = open(path, encoding='utf-8').read()
        if a.restore:
            new = MACRO_USE.sub(lambda m: lane_lines(m.group(1), m.group(2)), text)
        else:
            new, n = LANES.subn(lambda m: '%sREX_VPKD3D_2101010(vTemp, temp, %s);\n' % (m.group(1), m.group(2)), text)
            found += n
        if new != text:
            changed += 1
            if not a.check:
                open(path, 'w', encoding='utf-8', newline='\n').write(new)
    pch = pchs[0]
    text = open(pch, encoding='utf-8').read()
    if MARKER in text:
        start = text.index(MARKER)
        text = text[:start] + text[text.index(END, start) + len(END):]
    if not a.restore:
        if ANCHOR not in text:
            sys.exit('ERROR (post-codegen patch): vpkd3d_neon: no %s in %s' % (ANCHOR, pch))
        text = text.replace(ANCHOR, MACROS + ANCHOR, 1)
    if not a.check and text != open(pch, encoding='utf-8').read():
        open(pch, 'w', encoding='utf-8', newline='\n').write(text)
    print('vpkd3d_neon: %s %d vpkd3d128 type-2 (2:10:10:10) sites in %d files' % (
        'restored' if a.restore else 'NEON forms at', found, changed))


if __name__ == '__main__':
    main()
