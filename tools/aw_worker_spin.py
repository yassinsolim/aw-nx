#!/usr/bin/env python3
"""aw-nx (2026-11-30): Advanced Warfare's job worker gives its core up while it spins (post-codegen step).

The campaign's worker loop (sub_825E1AB0, default.xex) looks through its 37 job queues and, while the queue the shared
hint names is closed to it, starts over at once: no kernel call, no spin-wait hint instruction. On the 360 each worker
has a hardware thread of its own; on the Switch 12 game threads share four cores, and the console profile (r9-final-2)
had 42 % of Worker2's samples in this loop itself: a seventh of a core spent looking.

The backward branch taken after a pass that found no job (`bne cr6,0x825e1b34` at loc_825E1C80) calls
REX_AW_WORKER_SPIN() first: rex_aw_worker_spin (app/src/cpu/banjo_enhancements.cpp, the key aw_worker_spin_yield), a
yield of the core to a thread queued for it. Timing only: the guest's registers and memory are as before.

SwitchRebase11 (2026-11-30): the same branch in the two other loops of that shape. sub_825E1870 is the loop of the
first two workers (loc_825E1A38, the same macro). sub_825E15D0 is the loop every other thread waits in for its jobs
to end, doing jobs meanwhile (loc_825E16EC, after its "are mine done" call): 6.0 % of the main thread's samples on the
console (r11-prof), 1.3 % of the Server's. It calls REX_AW_ASSIST_SPIN(): rex_aw_assist_spin, the key
aw_assist_spin_yield.

  python tools/aw_worker_spin.py --gen app/generated [--check] [--restore]
Idempotent; a tree without the functions (another program) is left alone, a function without its anchor is an error.
"""
import argparse
import glob
import os
import re
import sys

# (function, the label line the test stands under or None, the comment and statement of the branch, the macro)
SITES = [
    ('sub_825E1AB0', 'loc_825E1C80:\n', '\t// bne cr6,0x825e1b34\n', 'if (!cr6.eq) goto loc_825E1B34;', 'REX_AW_WORKER_SPIN'),
    ('sub_825E1870', 'loc_825E1A38:\n', '\t// bne cr6,0x825e191c\n', 'if (!cr6.eq) goto loc_825E191C;', 'REX_AW_WORKER_SPIN'),
    ('sub_825E15D0', None, '\t// bne cr6,0x825e1618\n', 'if (!cr6.eq) goto loc_825E1618;', 'REX_AW_ASSIST_SPIN'),
]
TEST = '\t// cmpwi cr6,r27,0\n\tcr6.compare<int32_t>(r27.s32, 0, xer);\n'
MARKER = '// rexglue ports: Advanced Warfare\'s worker loop yields while it spins (tools/aw_worker_spin.py)'
END = '// (end of tools/aw_worker_spin.py)\n'
MACROS = MARKER + '''
#ifndef REX_AW_WORKER_SPIN
extern "C" void rex_aw_worker_spin(void);
#define REX_AW_WORKER_SPIN() rex_aw_worker_spin()
#endif
#ifndef REX_AW_ASSIST_SPIN
extern "C" void rex_aw_assist_spin(void);
#define REX_AW_ASSIST_SPIN() rex_aw_assist_spin()
#endif
''' + END
ANCHOR = '#define REX_LOAD_U8(x)'


def forms(site):
    _, label, comment, branch, macro = site
    old = (label or '') + TEST + comment + '\t' + branch + '\n'
    return old, old.replace(branch, branch.replace('goto', '{ %s(); goto' % macro) + ' }')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', required=True)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--restore', action='store_true')
    a = ap.parse_args()
    pchs = glob.glob(os.path.join(a.gen, '*_pch.h'))
    if len(pchs) != 1:
        sys.exit('ERROR (post-codegen patch): aw_worker_spin: no single *_pch.h in %s' % a.gen)
    states = []
    files = sorted(glob.glob(os.path.join(a.gen, '*_recomp.*.cpp')))
    for site in SITES:
        name = site[0]
        old_form, new_form = forms(site)
        head_re = re.compile(r'^DEFINE_REX_FUNC\((?:__imp__)?%s\) \{$' % name, re.M)
        state = 'is not in this tree'
        for path in files:
            text = open(path, encoding='utf-8').read()
            head = head_re.search(text)
            if not head:
                continue
            end = text.find('\nDEFINE_REX_FUNC(', head.end())
            body = text[head.start():end if end >= 0 else len(text)]
            if a.restore:
                new = body.replace(new_form, old_form)
                state = 'restored'
            elif new_form in body:
                new = body
                state = 'already yields'
            elif body.count(old_form) == 1:
                new = body.replace(old_form, new_form)
                state = 'yields at its empty pass'
            else:
                sys.exit('ERROR (post-codegen patch): aw_worker_spin: %s in %s has no empty-pass branch as expected '
                         '(another generator form?)' % (name, path))
            if new != body and not a.check:
                open(path, 'w', encoding='utf-8', newline='\n').write(text[:head.start()] + new + text[head.start() + len(body):])
            break
        states.append('%s %s' % (name, state))
    pch = pchs[0]
    text = open(pch, encoding='utf-8').read()
    if MARKER in text:
        start = text.index(MARKER)
        text = text[:start] + text[text.index(END, start) + len(END):]
    if not a.restore:
        if ANCHOR not in text:
            sys.exit('ERROR (post-codegen patch): aw_worker_spin: no %s in %s' % (ANCHOR, pch))
        text = text.replace(ANCHOR, MACROS + ANCHOR, 1)
    if not a.check and text != open(pch, encoding='utf-8').read():
        open(pch, 'w', encoding='utf-8', newline='\n').write(text)
    print('aw_worker_spin: ' + '; '.join(states))


if __name__ == '__main__':
    main()
