#!/usr/bin/env python3
"""aw-nx (2026-11-30): Advanced Warfare's final composite (pixel shader C27125024F8A4212) without its flow-control
loop (a step after tools/deko3d_glsl_opt.py, on the game shaders' GLSL folder).

The shader is the frame's last full-screen pass at 1280x720: scene, two more layers and the depth (four fetches), a
blend of the three by depth, a colour curve from a 1D table (three fetches) and the tint. Its microcode has two
conditional jumps, so the translator wrote it as a state machine, `for (;;) { switch (pc) ... continue; }`, with every
path's code repeated in each case (2,362 lines). Only two paths can run: depth above 0.984375 (case 0 -> 4 -> 5 -> 6)
and at or below it (case 0 -> 5 -> 6); they differ in one expression. On the console the draw took 4.4 to 4.7 ms of
GPU time a frame (r9-shaders).

This writes the same statements straight: case 0's fetches, the one expression chosen by the depth test, then case
5's and case 6's bodies once. Every float operation is the original's own text in the original order (the select is
the test the jumps made, a NaN depth included), so the picture is the same. Checked by shape: a GLSL that does not
have exactly the expected pieces is an error, not a guess.

  python tools/aw_composite_glsl.py --glsl out/deko3d_shaders/glsl_opt [--check]
Idempotent (a rewritten file has no loop and carries the marker).
"""
import argparse
import os
import sys

NAME = 'ps_C27125024F8A4212.glsl'
MARKER = '    // aw-nx: the flow-control loop written straight (tools/aw_composite_glsl.py)\n'


def between(text, start, end, what):
    """The text between the only `start` and the first `end` after it."""
    if text.count(start) != 1:
        sys.exit('aw_composite_glsl: %s: %d of %r (expected 1)' % (what, text.count(start), start))
    a = text.index(start) + len(start)
    b = text.find(end, a)
    if b < 0:
        sys.exit('aw_composite_glsl: %s: no %r after its start' % (what, end))
    return text[a:b]


def rewrite(text):
    loop = '    for (;;)\n    {\n'
    tail = '        break;\n    }\n    out_var_SV_Target0 = _999;\n'
    if text.count(loop) != 1 or text.count(tail) != 1:
        sys.exit('aw_composite_glsl: not the shape expected (the loop or its end)')
    head = text[:text.index(loop)]
    rest = text[text.index(tail) + len('        break;\n    }\n'):]
    decls = between(text, loop, '        if (_147 == 3)\n', 'the declarations')
    case0 = between(text, '            case 0u:\n            {\n', '                bool _613 = !_612;\n', 'case 0')
    case5 = between(text, '            case 5u:\n            {\n', '            }\n            case 6u:\n', 'case 5')
    case6 = between(text, '            case 6u:\n            {\n',
                    '                _999 = _998;\n                break;\n            }\n            case 7u:\n', 'case 6')
    # What the pieces must define and use for the lines below to be the jumps' own.
    for piece, name, needs in ((case0, 'case 0', ('_608 = ', '_609 = ', '_610 = ', '_611 = ', '_612 = (0.984375 - _601.x) >= 0.0;',
                                                   '_603.y = _601.x;', '_603.x = _601.x + (-0.984375);', '_609 = _423.xzyw;')),
                               (case5, 'case 5', ('vec4 _664 = _662.xxxx;', '_691 = _660;', '_692 = _661;', '_694 = _684;',
                                                   'vec3 _682 = _663.xyz;')),
                               (case6, 'case 6', ('vec3 _696 = _692.xzy;', 'vec3 _701 = _691.xzy;', 'discard;'))):
        for need in needs:
            if need not in piece:
                sys.exit('aw_composite_glsl: %s has no %r' % (name, need))
    if 'continue' in case5 + case6 or '_147' in case0 + case5 + case6 or '_662.' in case5.replace('_662.xxxx', ''):
        sys.exit('aw_composite_glsl: the paths are not straight (a jump inside case 5 or 6, or another use of the argument)')
    for line in ('float _654 = _650 * g_UboPixel.v[36u].x;', 'float _656 = _654 + g_UboPixel.v[36u].z;',
                 'float _657 = clamp(_656, 0.0, 1.0);', 'float _626 = _622 * g_UboPixel.v[11u].y;',
                 'float _628 = _626 + g_UboPixel.v[11u].w;', 'float _629 = clamp(_628, 0.0, 1.0);',
                 'float _633 = max(_631, _632);', 'float _632 = _617.w;', 'float _622 = _618.y;', 'float _650 = _645.x;'):
        if line not in text:
            sys.exit('aw_composite_glsl: the chosen expression changed (no %r)' % line)
    chosen = (
        '                float aw_t;\n'
        '                if (!_612)\n'
        '                {\n'  # case 4: the depth above 0.984375
        '                    float _650 = _610.x;\n'
        '                    float _654 = _650 * g_UboPixel.v[36u].x;\n'
        '                    float _656 = _654 + g_UboPixel.v[36u].z;\n'
        '                    aw_t = clamp(_656, 0.0, 1.0);\n'
        '                }\n'
        '                else\n'
        '                {\n'  # case 0's own end, then the jump to 5
        '                    float _622 = _610.y;\n'
        '                    float _626 = _622 * g_UboPixel.v[11u].y;\n'
        '                    float _628 = _626 + g_UboPixel.v[11u].w;\n'
        '                    float _629 = clamp(_628, 0.0, 1.0);\n'
        '                    float _632 = _609.w;\n'
        '                    aw_t = max(_629, _632);\n'
        '                }\n'
        '                _660 = _608;\n'
        '                _661 = _609;\n'
        '                _662 = vec4(aw_t);\n'
        '                _663 = _611;\n')
    return head + MARKER + '    {\n' + decls + '        {\n' + case0 + chosen + case5 + case6 + \
        '                _999 = _998;\n        }\n    }\n' + rest


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--glsl', required=True)
    ap.add_argument('--check', action='store_true')
    a = ap.parse_args()
    path = os.path.join(a.glsl, NAME)
    if not os.path.exists(path):
        print('aw_composite_glsl: no %s in %s (another program): nothing done' % (NAME, a.glsl))
        return
    text = open(path, encoding='utf-8', newline='').read()
    if MARKER in text:
        print('aw_composite_glsl: %s is straight already' % NAME)
        return
    new = rewrite(text)
    if not a.check:
        open(path, 'w', encoding='utf-8', newline='').write(new)
    print('aw_composite_glsl: %s: %d lines to %d, 16 texture fetches in the text to %d' % (
        NAME, text.count('\n'), new.count('\n'), new.count('= texture(')))


if __name__ == '__main__':
    main()
