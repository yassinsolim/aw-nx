#!/usr/bin/env python3
# switch_profile.py <profile.txt> <aw.elf> [from_s] [to_s] [top]
# Sums the MW2_PROFILE sections (runtime/switch/crash_switch.cpp) stamped
# inside [from_s, to_s] of the run and prints, per thread, where it ran (by
# function) and what it waited in (by svc, its callers, the runtime functions
# on its stack and the hang mark it was under). ADDR2LINE overrides devkitA64's.
import collections, os, subprocess, sys

path, elf = sys.argv[1], sys.argv[2]
lo = float(sys.argv[3]) if len(sys.argv) > 3 else 0.0
hi = float(sys.argv[4]) if len(sys.argv) > 4 else 1e9
top = int(sys.argv[5]) if len(sys.argv) > 5 else 12
FRAMES = 4  # crash_switch.cpp kFrames: frame records, then scanned return addresses (a section's `F` line says)
RUNTIME = 4  # C++ functions shown from the scanned return addresses
ADDR2LINE = os.environ.get('ADDR2LINE', '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-addr2line')

SVC = {0x0B: 'SleepThread', 0x18: 'WaitSynchronization', 0x1A: 'ArbitrateLock', 0x1C: 'WaitProcessWideKey',
       0x34: 'WaitForAddress', 0x1D: 'SignalProcessWideKey', 0x1B: 'ArbitrateUnlock', 0x35: 'SignalToAddress'}

threads = {}
use = False
cur = None
for line in open(path, errors='replace'):
    if line.startswith('=='):
        try:
            t = float(line.split()[1])
        except (IndexError, ValueError):
            t = 0.0
        use = lo <= t <= hi
        continue
    if line.startswith('F '):
        FRAMES = int(line.split()[1])
        continue
    if not use:
        continue
    if line.startswith('T '):
        _, handle, total, name = line.rstrip('\n').split(' ', 3)
        cur = threads.setdefault(handle, {'name': name, 'total': 0, 'rows': collections.Counter()})
        cur['total'] += int(total)
        continue
    line, _, mark = line.rstrip('\n').partition(' |')
    n, svc, pc, lr, *rest = line.split()
    cur['rows'][(int(svc), int(pc, 16), int(lr, 16), mark) + tuple(int(a, 16) for a in rest)] += int(n)

addrs = set()
for t in threads.values():
    for key in t['rows']:
        addrs.update(a for a in key[1:3] + key[4:] if a)
addrs = sorted(addrs)
names = {}
CHUNK = 4000
for i in range(0, len(addrs), CHUNK):
    part = addrs[i:i + CHUNK]
    out = subprocess.run([ADDR2LINE, '-f', '-C', '-e', elf],
                         input='\n'.join(hex(a) for a in part), capture_output=True, text=True).stdout.split('\n')
    for j, a in enumerate(part):
        fn = out[2 * j] if 2 * j < len(out) else '?'
        names[a] = fn[:90]

def fn(a):
    return names.get(a, '?') if a else '-'

for handle, t in sorted(threads.items(), key=lambda kv: -kv[1]['total']):
    rows = t['rows']
    total = sum(rows.values())
    if not total:
        continue
    running = collections.Counter()
    waits = collections.Counter()
    for key, n in rows.items():
        svc, pc, lr, mark, chain = key[0], key[1], key[2], key[3], key[4:]
        f = fn(pc)
        # A thread blocked in the kernel is paused on its svc instruction: the
        # libnx wrapper is a leaf, so lr names the caller.
        if svc >= 0 or f.startswith('svc'):
            names_ = [fn(lr)]
            for a in chain[:FRAMES]:
                if a and fn(a) != names_[-1]:
                    names_.append(fn(a))
            # The first C++ (runtime) function among the stack's return
            # addresses: Mesa and libnx are C.
            runtime = []
            for a in chain[FRAMES:]:
                if a and '::' in fn(a) and fn(a) not in runtime:
                    runtime.append(fn(a))
            runtime = ' / '.join(r[:70] for r in runtime[:RUNTIME]) or '?'
            waits[(f,) + tuple(names_) + ('=> ' + runtime, '[' + (mark or '-') + ']')] += n
        else:
            running[f] += n
    run = sum(running.values())
    print(f'==== {t["name"]} [{handle}]: {total} samples, running {100.0 * run / total:.1f}%')
    for f, n in running.most_common(top):
        print(f'   run {100.0 * n / total:5.1f}%  {f}')
    for key, n in waits.most_common(max(4, top // 2)):
        print(f'  wait {100.0 * n / total:5.1f}%  ' + ' <- '.join(k if k.startswith('=>') else k[:48] for k in key))
