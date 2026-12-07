"""What each of the game's threads waited for in a frame, from a pacing trace.

python pacing_table.py <pacing.txt> [--from <s>] [--to <s>] [--sites <n>] [--frames]

The trace is MW2_TRACE_PACING=<file> (runtime/pacing_trace.h; MW2_TRACE_PACING_FROM=<seconds> starts it late): one
"microseconds event value thread" a line, written at the run's end. "# <thread id> <name>" lines name the threads
(the Switch's and Linux's traces have them; without, a thread is named by what it did).

Printed, all per frame (a frame ends where the ring consumer parses the title's swap, event S):
  - the frame: how many, how long, and how that length spreads against 16.7 ms steps
  - the ring consumer: at work in its batches, and with nothing to read
  - the presenting thread (the title's Backend): inside D3D's present, and outside it
  - every thread that waited: asleep in a kernel wait or a timed sleep (by the guest address that called, with the
    two callers above it), spinning on an engine predicate, and the rest, which is running or wanting a core:
    the trace cannot tell those two apart, the `cores:` and `threads:` lines of the log can
With --frames the first 40 frames are listed one a line: where the swap came against the present and the batches.
"""
import collections
import sys


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    path = args[0]
    lo = float(args[args.index('--from') + 1]) * 1e6 if '--from' in args else None
    hi = float(args[args.index('--to') + 1]) * 1e6 if '--to' in args else None
    top = int(args[args.index('--sites') + 1]) if '--sites' in args else 6
    names = {}
    events = []
    with open(path, errors='replace') as f:
        for line in f:
            if line.startswith('#'):
                p = line.split(None, 2)
                if len(p) >= 3:
                    names[int(p[1])] = p[2].strip()
                continue
            p = line.split()
            if len(p) != 4:
                continue
            at = int(p[0])
            if (lo is not None and at < lo) or (hi is not None and at > hi):
                continue
            events.append((at, p[1], int(p[2]), int(p[3])))
    if not events:
        print('no events')
        return 1
    events.sort(key=lambda e: e[0])
    t0, t1 = events[0][0], events[-1][0]
    by_thread = collections.defaultdict(list)
    for e in events:
        by_thread[e[3]].append(e)
    consumer = next((t for t, ev in by_thread.items() if any(e[1] == 'S' for e in ev)), None)
    presenter = next((t for t, ev in by_thread.items() if any(e[1] == 'P' for e in ev)), None)
    swaps = [e[0] for e in by_thread.get(consumer, []) if e[1] == 'S']
    world = [e[0] for e in by_thread.get(consumer, []) if e[1] == 'F' and e[2] == 1]
    frames = max(1, len(swaps) - 1)
    span = (swaps[-1] - swaps[0]) if len(swaps) > 1 else (t1 - t0)
    if len(swaps) > 1:
        # Everything below is of the frames between the first swap and the last.
        for t in list(by_thread):
            by_thread[t] = [e for e in by_thread[t] if swaps[0] <= e[0] <= swaps[-1]]
    print(f'{path}: {len(events)} events over {(t1 - t0) / 1e6:.1f} s, {len(swaps)} swaps parsed '
          f'({len(world)} frames of the world finished), a frame every {span / frames / 1000:.2f} ms '
          f'({1e6 * frames / span:.1f} a second)')
    if len(swaps) > 2:
        steps = collections.Counter()
        for a, b in zip(swaps, swaps[1:]):
            ms = (b - a) / 1000
            steps['under 12.5' if ms < 12.5 else '12.5-20.8 (one blank)' if ms < 20.8 else '20.8-29.2 (between)'
                  if ms < 29.2 else '29.2-37.5 (two blanks)' if ms < 37.5 else '37.5-45.8 (between)' if ms < 45.8
                  else '45.8-54.2 (three blanks)' if ms < 54.2 else 'longer'] += 1
        order = ['under 12.5', '12.5-20.8 (one blank)', '20.8-29.2 (between)', '29.2-37.5 (two blanks)',
                 '37.5-45.8 (between)', '45.8-54.2 (three blanks)', 'longer']
        print('  swap to swap, ms: ' + ', '.join(f'{k} {100 * steps[k] / frames:.0f}%' for k in order if steps[k]))

    def label(t):
        if t in names:
            return names[t]
        if t == consumer:
            return 'gpu ring consumer'
        if t == presenter:
            return 'the presenting thread (Backend)'
        return f'thread {t}'

    def inside(ev, a, b):
        """Sum of intervals opened by an event of `a` and closed by the next of `b`, clipped to the swaps' span."""
        total, since, count = 0, None, 0
        for e in ev:
            if e[1] in a and since is None:
                since = e[0]
            elif e[1] in b and since is not None:
                total += e[0] - since
                count += 1
                since = None
        return total, count

    if consumer is not None:
        busy, batches = inside(by_thread[consumer], 'B', 'E')
        print(f'  {label(consumer)}: at work in its batches {busy / frames / 1000:.2f} ms a frame '
              f'({batches / frames:.0f} batches), nothing to read {(span - busy) / frames / 1000:.2f} ms')
    if presenter is not None:
        held, calls = inside(by_thread[presenter], 'P', 'p')
        print(f'  {label(presenter)}: inside D3D\'s present {held / max(1, calls) / 1000:.2f} ms a present '
              f'({calls} presents), outside it {(span - held) / frames / 1000:.2f} ms a frame')

    print()
    print('  per frame, ms: asleep in a kernel wait or sleep | on an engine predicate (outside those) | the rest '
          '(running, or wanting a core)')
    rows = []
    for t, ev in by_thread.items():
        sites = collections.defaultdict(lambda: [0, 0])
        asleep = 0
        predicate = 0
        open_wait = None       # (since, kind, lr, [callers])
        open_pred = None       # (since, asleep inside it so far)
        for e in ev:
            at, kind, value = e[0], e[1], e[2]
            if kind in 'KD':
                open_wait = [at, kind, value, []]
            elif kind == 'X' and open_wait is not None:
                open_wait[3].append(value)
            elif kind == 'k' and open_wait is not None:
                took = at - open_wait[0]
                asleep += took
                key = (open_wait[1], open_wait[2], tuple(open_wait[3]))
                sites[key][0] += took
                sites[key][1] += 1
                if open_pred is not None:
                    open_pred[1] += took
                open_wait = None
            elif kind == 'W':
                open_pred = [at, 0, value]
            elif kind == 'R' and open_pred is not None:
                took = at - open_pred[0] - open_pred[1]
                predicate += took
                key = ('W', open_pred[2], ())
                sites[key][0] += took
                sites[key][1] += 1
                open_pred = None
        if not asleep and not predicate and t not in (consumer, presenter):
            continue
        rows.append((asleep + predicate, t, asleep, predicate, sites))
    rows.sort(key=lambda r: label(r[1]))
    for _, t, asleep, predicate, sites in rows:
        rest = span - asleep - predicate
        print(f'  {label(t)}: {asleep / frames / 1000:6.2f} | {predicate / frames / 1000:6.2f} | '
              f'{rest / frames / 1000:6.2f}')
        ranked = sorted(sites.items(), key=lambda kv: -kv[1][0])[:top]
        for (kind, lr, callers), (took, count) in ranked:
            if took / frames < 50:      # under 0.05 ms a frame
                continue
            what = {'K': 'wait', 'D': 'sleep', 'W': 'predicate'}[kind]
            chain = ' <- '.join(f'{c:08X}' for c in callers)
            where = f'sub_{lr:08X}' if kind == 'W' else f'{lr:08X}' + (f' <- {chain}' if chain else '')
            print(f'        {took / frames / 1000:6.2f} ms a frame in {count / frames:5.1f} {what}s from {where}'
                  f'  ({took / max(1, count) / 1000:.2f} ms each)')

    if '--frames' in args and consumer is not None and presenter is not None:
        print()
        print('  frame: swap parsed at (ms) | since the swap before | the present that wrote it: began, ended '
              '(ms before the swap was parsed) | consumer at work between the two swaps')
        presents = []
        since = None
        for e in by_thread[presenter]:
            if e[1] == 'P':
                since = e[0]
            elif e[1] == 'p' and since is not None:
                presents.append((since, e[0]))
                since = None
        batches = []
        since = None
        for e in by_thread[consumer]:
            if e[1] == 'B':
                since = e[0]
            elif e[1] == 'E' and since is not None:
                batches.append((since, e[0]))
                since = None
        for i in range(1, min(len(swaps), 41)):
            a, b = swaps[i - 1], swaps[i]
            mine = [p for p in presents if p[0] <= b]
            p = mine[-1] if mine else None
            work = sum(min(e, b) - max(s, a) for s, e in batches if e > a and s < b)
            began = f'{(b - p[0]) / 1000:6.2f}' if p else '     -'
            ended = f'{(b - p[1]) / 1000:6.2f}' if p else '     -'
            print(f'  {i:3d}: {(b - swaps[0]) / 1000:8.2f} | {(b - a) / 1000:6.2f} | {began} {ended} | '
                  f'{work / 1000:6.2f}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
