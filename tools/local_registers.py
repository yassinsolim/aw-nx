#!/usr/bin/env python3
"""The registers a recompiled function uses only for itself, kept in locals (the Switch build).

XenonRecomp keeps the PowerPC's argument registers -- r3 to r10, f1 to f13, v0 to v13 -- in the context that every
function is given, since a function may read there what its caller left. A compiler cannot know which of them
nobody will read, so every value a function works out in one of them is written to memory before it calls or
returns, and in a loop with a memory barrier or a mode change in it, every time round. Most are scratch: the title's
own compiler used r9 or v13 for a moment and no other function ever looks.

This reads the whole title and finds, for every function and every such register, the stretches in which a value is
set and used without any other function being able to see it. In a copy of the generated code (tools/direct_calls.py
calls this for its own copies) those stretches use a local of the same name:

    ctx.r9.s64 = ctx.r3.s64 + 4;          is        r9.s64 = ctx.r3.s64 + 4;

What another function can see, and what is therefore left alone:
  - what a called function reads before it sets it, itself or through the ones it calls;
  - what a caller reads after the call: at every place the function is called from, and on to that caller's own
    callers;
  - the arguments, at a call this cannot follow: of an import, or through a pointer; and everything at a call of a
    function the runtime names, and at its end, since a hook may take its place or read what it left;
  - everything, in and around a function with a statement this does not know.
Between the title's own functions nothing is assumed of a calling convention; it is read out of the code. At the
calls that cannot be followed the console's is: a function gets its arguments in r3 to r10, f1 to f13 and v1 to
v13, set by its caller, and leaves its result in r3, r4, f1 or v1. So a register that is none of those four is not
taken to have come from the function called before (`flow` below).

The return address is a register like the others here: where the function called neither reads it nor calls on, its
store before the call goes too. r1 and r13 stay in the context always.

    tools/local_registers.py --tree ppc_aw_mp_tu17       what it would do, in numbers
"""
import argparse
import collections
import concurrent.futures
import os
import re
import sys

NAMES = ([f"r{n}" for n in range(3, 11)] + [f"f{n}" for n in range(0, 14)] + [f"v{n}" for n in range(0, 14)] + ["lr"])
BIT = {name: 1 << n for n, name in enumerate(NAMES)}
ALL = (1 << len(NAMES)) - 1


def bits_of(*names):
    return sum(BIT[name] for name in names)


# What a function this cannot follow reads of what its caller set (r3 to r10, f1 to f13, v1 to v13, the return
# address), and what it, or the runtime, reads of what a function before it returned.
ARGUMENTS = ALL & ~bits_of("f0", "v0")
RESULTS = bits_of("r3", "r4", "f1", "v1")

START = re.compile(r"^PPC_FUNC_IMPL\(__imp__(\w+)\) \{$")
_REGISTER = r"r(?:[3-9]|10)|f(?:\d|1[0-3])|v(?:\d|1[0-3])"
MENTION = re.compile(rf"\bctx\.({_REGISTER}|lr)\b")
# A statement that sets the whole of a register, and does so last.
SETS = re.compile(rf"^(?:ctx\.(?=(?:r\d+\.[su]64|f\d+\.(?:f64|[su]64)|v\d+|lr) = )({_REGISTER}|lr)\b"
                  rf"|simde_mm_store_(?:si128|ps)\((?:\(simde__m128i\*\))?ctx\.({_REGISTER})\.\w+, )")
CALL = re.compile(r"^(\w+)\(ctx, base\);$")
INDIRECT = re.compile(r"^PPC_CALL_INDIRECT_FUNC\([\w.]+\);$")
LABEL = re.compile(r"^(loc_[0-9A-F]+):$")
GOTO = re.compile(r"^goto (loc_[0-9A-F]+);$")
IF_GOTO = re.compile(r"^if \(.*\) goto (loc_[0-9A-F]+);$")
IF_RETURN = re.compile(r"^if \(.*\) return;$")
OPENS = re.compile(r"^(?:if \(.*\)|else|(for) \(.*\)|(switch) \(.*\)) \{$")
FOR = re.compile(r"^for \(.*\)$")
CASE = re.compile(r"^(?:case \d+|default):$")
IF_ONE = re.compile(r"^if \([^{}]*\) [^{}]*;$")
# The context used as a whole: setjmp's two copies of it, and switch/tune_ppc.sh's barrier. A call that CALL does not
# know is of the last kind, and so is anything else with the context in it: nothing is known of those.
WHOLE = re.compile(r"^(?:env = ctx|if \(temp\.s64 != 0\) ctx = env|__asm__ __volatile__\(\"\" :: \"r\"\(&ctx\) : \"memory\"\));$")
OTHER = re.compile(r"\bctx\b(?!\.\w)")


class Unknown(Exception):
    pass


class Function:
    """One function: its statements, what each does to the registers, and where each may go on to.

    at       the line in the file of each statement
    sets     the registers a statement sets whole
    mentions the registers it names, sets included
    reads    the registers it reads or sets in part
    calls    statement -> the function called, None through a pointer
    after    statement -> the statements that may follow; len(at) is the return
    whole    the statements that use the context as a whole (WHOLE)
    opaque   nothing is known of it"""
    __slots__ = ("name", "at", "sets", "mentions", "reads", "calls", "after", "whole", "opaque", "prologue")

    def __init__(self, name):
        self.name = name
        self.at, self.sets, self.mentions, self.reads = [], [], [], []
        self.calls, self.after = {}, []
        self.whole = set()
        self.opaque = False
        self.prologue = -1


def parse(name, lines, first):
    """The function whose body is `lines`, the first of them at line `first` of its file."""
    f = Function(name)
    text = []
    for n, line in enumerate(lines):
        s = line.strip()
        if s == "PPC_FUNC_PROLOGUE();":
            f.prologue = first + n
            continue
        if not s or s.startswith("//"):
            continue
        cut = s.find("; //")
        text.append(s if cut < 0 else s[:cut + 1])
        f.at.append(first + n)
    end = len(text)
    labels = {m.group(1): n for n, s in enumerate(text) if (m := LABEL.match(s))}
    stack = []          # (what opened it, statement) of each brace not yet closed
    jumps = []          # (statement, the statement after which the brace it opened closes)
    after = [[n + 1] for n in range(end)]
    for n, s in enumerate(text):
        sets = reads = mentions = 0
        found = MENTION.findall(s)
        for register in found:
            mentions |= BIT[register]
        if mentions:
            m = SETS.match(s)
            if m:
                register = next(g for g in m.groups() if g)
                sets = BIT[register]
                for other in MENTION.findall(s, m.end()):
                    reads |= BIT[other]
            else:
                reads = mentions
        f.sets.append(sets)
        f.reads.append(reads)
        f.mentions.append(mentions)
        if sets:
            if OTHER.search(s):
                f.opaque = True
        else:
            if (m := GOTO.match(s)):
                after[n] = [labels[m.group(1)]]
            elif (m := IF_GOTO.match(s)):
                after[n].append(labels[m.group(1)])
            elif s == "return;":
                after[n] = [end]
            elif IF_RETURN.match(s):
                after[n].append(end)
            elif (m := OPENS.match(s)):
                stack.append(("for" if m.group(1) else "switch" if m.group(2) else "if", n))
            elif s == "}":
                if not stack:
                    raise Unknown(f"{name}: a brace closed that was not opened")
                kind, opened = stack.pop()
                jumps.append((opened, n + 1))
                if kind == "for":
                    after[n].append(opened)
            elif FOR.match(s):
                # The next statement, any number of times.
                after[n].append(n + 2)
                after[n + 1].append(n)
            elif INDIRECT.match(s):
                f.calls[n] = None
            elif (m := CALL.match(s)):
                f.calls[n] = m.group(1)
            elif WHOLE.match(s):
                f.whole.add(n)
                f.sets[n], f.reads[n], f.mentions[n] = 0, ALL, ALL
            elif s.startswith(("if ", "for ", "while ", "do", "else", "switch ")) and not IF_ONE.match(s):
                f.opaque = True
            elif OTHER.search(s) or " goto " in s or "return" in s:
                f.opaque = True
    if stack:
        raise Unknown(f"{name}: a brace not closed")
    for opened, closed in jumps:
        # A switch goes to its cases, which are inside its braces: every statement of them is a goto.
        after[opened].append(closed)
    # Every case label of a switch is reached from its head.
    head = []
    for n, s in enumerate(text):
        m = OPENS.match(s)
        if m:
            head.append((m.group(2), n))
        elif s == "}":
            head.pop()
        elif CASE.match(s):
            if not head or not head[-1][0]:
                f.opaque = True
            else:
                after[head[-1][1]].append(n)
    f.after = [sorted({min(k, end) for k in targets}) for targets in after]
    return f


def parse_file(path):
    with open(path, encoding="utf-8", newline="") as handle:
        lines = handle.read().split("\n")
    out, n = [], 0
    while n < len(lines):
        m = START.match(lines[n])
        if not m:
            n += 1
            continue
        first = n + 1
        while lines[n] != "}":
            n += 1
        out.append(parse(m.group(1), lines[first:n], first))
    return path, out


def blocks_of(f):
    """The function as straight stretches: [(first, last + 1)], the stretches each may go on to, and the return as
    the stretch after the last."""
    end = len(f.at)
    leaders = {0, end}
    for n, targets in enumerate(f.after):
        if targets != [n + 1]:
            leaders.update(targets)
            leaders.add(n + 1)
    order = sorted(leaders)
    index = {n: i for i, n in enumerate(order)}
    spans = list(zip(order, order[1:]))
    following = [[index[t] for t in f.after[last - 1]] for _, last in spans]
    return spans, following


class Title:
    def __init__(self, functions, named):
        self.functions = {f.name: f for f in functions}
        self.named = named
        self.shape = {f.name: blocks_of(f) for f in functions if f.at}
        self.callers = collections.defaultdict(set)
        for f in functions:
            for callee in f.calls.values():
                if callee is not None:
                    self.callers[callee].add(f.name)
        self.may = {}       # what a function may have set when it returns
        self.must = {}      # what it has set whenever it returns
        self.uses = {}      # what it reads of what its caller left
        self.flow = {}      # and of that, what may have come from a function called before it
        self.results = {}   # what is read after it returned
        for f in functions:
            known = self.known(f.name)
            self.may[f.name] = 0 if known else ALL
            self.must[f.name] = ALL if known else 0
            self.uses[f.name] = 0 if known else ALL
            self.flow[f.name] = ALL if f.opaque else 0
            self.results[f.name] = ALL if f.name in named else RESULTS
        self._settle(self._sets_of)
        self._settle(self._uses_of)
        self._find_results()

    def known(self, name):
        """Whether a call of it is a call of the function this read."""
        f = self.functions.get(name)
        return f is not None and name not in self.named and not f.opaque

    def call(self, callee, flow=False):
        """(what it reads, what it may set, what it always sets) of a call. With `flow`, what it reads is only what
        another function may have left there for it (see the top of the file)."""
        known = callee in self.functions and self.known(callee)
        if flow:
            uses = self.flow[callee] if callee in self.functions else RESULTS
        elif known:
            uses = self.uses[callee]
        else:
            uses = ALL if callee in self.named else ARGUMENTS
        return (uses, self.may[callee], self.must[callee]) if known else (uses, ALL, 0)

    def _settle(self, step):
        waiting = collections.deque(name for name, f in self.functions.items() if not f.opaque)
        queued = set(waiting)
        while waiting:
            name = waiting.popleft()
            queued.discard(name)
            if step(name):
                for caller in self.callers[name]:
                    if caller not in queued and not self.functions[caller].opaque:
                        queued.add(caller)
                        waiting.append(caller)

    def _sets_of(self, name):
        f = self.functions[name]
        if not self.known(name):
            return False
        may = 0
        for n, bits in enumerate(f.sets):
            may |= bits
        for n, bits in enumerate(f.reads):      # one that is set in part is named by a statement that is no SETS
            if bits and not f.sets[n]:
                may |= bits
        for callee in f.calls.values():
            may |= self.call(callee)[1]
        must = 0
        if f.at:
            spans, following = self.shape[name]
            gives = []
            for first, last in spans:
                bits = 0
                for n in range(first, last):
                    bits |= f.sets[n]
                    if n in f.calls:
                        bits |= self.call(f.calls[n])[2]
                gives.append(bits)
            come = [0] + [ALL] * len(spans)
            changed = True
            while changed:
                changed = False
                for b, targets in enumerate(following):
                    left = come[b] | gives[b]
                    for t in targets:
                        if come[t] & ~left:
                            come[t] &= left
                            changed = True
            must = come[-1]
        if (may, must) == (self.may[name], self.must[name]):
            return False
        self.may[name], self.must[name] = may, must
        return True

    def _back(self, f, n, live, flow=False):
        """What is live before statement n, given what is after it."""
        if n in f.calls:
            uses, _, must = self.call(f.calls[n], flow)
            return uses | (live & ~must)
        return self._reads(f, n, flow) | (live & ~f.sets[n])

    @staticmethod
    def _reads(f, n, flow):
        # setjmp's copy of the context keeps a register for a later reader, which is found by itself.
        return 0 if flow and n in f.whole else f.reads[n]

    def live(self, f, results, flow=False):
        """What is live at the start of each stretch, and at the return."""
        spans, following = self.shape[f.name]
        start = [0] * len(spans) + [results]
        # Each stretch once: what it reads first, and what it sets.
        reads, sets = [], []
        for first, last in spans:
            need, given = 0, 0
            for n in range(first, last):
                if n in f.calls:
                    uses, _, must = self.call(f.calls[n], flow)
                else:
                    uses, must = self._reads(f, n, flow), f.sets[n]
                need |= uses & ~given
                given |= must
            reads.append(need)
            sets.append(given)
        changed = True
        while changed:
            changed = False
            for b in range(len(spans) - 1, -1, -1):
                live = 0
                for t in following[b]:
                    live |= start[t]
                live = reads[b] | (live & ~sets[b])
                if live != start[b]:
                    start[b] = live
                    changed = True
        return start

    def _uses_of(self, name):
        f = self.functions[name]
        if not f.at:
            return False
        flow = self.live(f, 0, True)[0] | (0 if self.known(name) else RESULTS)
        uses = self.live(f, 0)[0] if self.known(name) else ALL
        if (uses, flow) == (self.uses[name], self.flow[name]):
            return False
        self.uses[name], self.flow[name] = uses, flow
        return True

    def _find_results(self):
        waiting = collections.deque(name for name in self.functions if self.functions[name].at)
        queued = set(waiting)

        def more(name, bits):
            if bits & ~self.results[name]:
                self.results[name] |= bits
                if name not in queued and self.functions[name].at:
                    queued.add(name)
                    waiting.append(name)

        while waiting:
            name = waiting.popleft()
            queued.discard(name)
            f = self.functions[name]
            if not f.calls:
                continue
            if f.opaque:
                for callee in f.calls.values():
                    if callee in self.functions:
                        more(callee, ALL)
                continue
            start = self.live(f, self.results[name], True)
            spans, following = self.shape[name]
            for b, (first, last) in enumerate(spans):
                live = 0
                for t in following[b]:
                    live |= start[t]
                for n in range(last - 1, first - 1, -1):
                    callee = f.calls.get(n)
                    if callee in self.functions:
                        more(callee, live)
                    live = self._back(f, n, live, True)

    def stretches(self, f):
        """Which mentions of a register can be of a local: ({statement: registers read}, {statement: registers
        set}, the registers the local begins with the context's value of)."""
        results = self.results[f.name]
        start = self.live(f, results)
        spans, following = self.shape[f.name]
        interesting = 0
        for bits in f.mentions:
            interesting |= bits
        end = len(spans)
        # A stretch of a register is a set of places joined; each is named by (register, block or statement), and
        # `seen` are the ones another function may see.
        parent = {}
        seen = set()

        def find(x):
            root = x
            while parent.setdefault(root, root) != root:
                root = parent[root]
            while parent[x] != root:
                parent[x], x = root, parent[x]
            return root

        def join(a, b):
            a, b = find(a), find(b)
            if a != b:
                parent[a] = b

        before, behind = {}, {}
        registers = [n for n in range(len(NAMES)) if interesting >> n & 1]
        for b, (first, last) in enumerate(spans):
            out = 0
            for t in following[b]:
                out |= start[t]
            lives = [0] * (last - first + 1)
            lives[-1] = out
            for n in range(last - 1, first - 1, -1):
                lives[n - first] = self._back(f, n, lives[n - first + 1])
            for r in registers:
                bit = 1 << r
                place = (r, "in", b)
                for n in range(first, last):
                    called = n in f.calls
                    if not called and not f.mentions[n] & bit:
                        continue
                    if called:
                        uses, may, must = self.call(f.calls[n])
                        if uses & bit:
                            seen.add(find(place))
                        if may & bit:
                            new = (r, "set", n)
                            if lives[n - first + 1] & bit:
                                seen.add(find(new))
                                if not must & bit:
                                    join(place, new)
                            place = new
                        continue
                    if f.reads[n] & bit:
                        before[r, n] = place
                    if f.sets[n] & bit:
                        place = (r, "set", n)
                        find(place)
                        behind[r, n] = place
                if out & bit:
                    for t in following[b]:
                        if start[t] & bit:
                            join(place, (r, "in", t))
        for r in registers:
            if results >> r & 1:
                seen.add(find((r, "in", end)))
        visible = {find(place) for place in seen}
        reads, sets = collections.defaultdict(int), collections.defaultdict(int)
        for (r, n), place in before.items():
            if find(place) not in visible:
                reads[n] |= 1 << r
        for (r, n), place in behind.items():
            if find(place) not in visible:
                sets[n] |= 1 << r
        begin = 0
        for r in registers:
            entry = (r, "in", 0)
            if start[0] >> r & 1 and find(entry) not in visible:
                begin |= 1 << r
        return reads, sets, begin


def rewrite(text, title, functions):
    """One generated file with its locals, and how many of its mentions of a register went to them and how many it
    has. `functions` are the file's own, as parse_file read them from this text."""
    lines = text.split("\n")
    moved = mentioned = 0
    for f in functions:
        mentioned += sum(bin(bits).count("1") for bits in f.mentions)
        if f.opaque or f.whole or not f.at or f.prologue < 0:
            continue
        reads, sets, begin = title.stretches(f)
        used = 0
        for n in reads.keys() | sets.keys():
            line = lines[f.at[n]]
            sets_here, reads_here = sets.get(n, 0), reads.get(n, 0)
            used |= sets_here | reads_here
            moved += bin(sets_here | reads_here).count("1")
            target = [bool(f.sets[n])]      # the first mention of a statement that sets a register is the one set

            def name(match):
                here = sets_here if target[0] else reads_here
                target[0] = False
                return match.group(1) if BIT[match.group(1)] & here else match.group(0)

            comment = line.find("; //")
            code = line if comment < 0 else line[:comment + 1]
            lines[f.at[n]] = MENTION.sub(name, code) + line[len(code):]
        for r, register in enumerate(NAMES):
            if used >> r & 1:
                kind = "uint64_t" if register == "lr" else "PPCVRegister" if register[0] == "v" else "PPCRegister"
                value = f" = ctx.{register}" if begin >> r & 1 else "{}"
                lines[f.prologue] += f"\n\t{kind} {register}{value};"
    return "\n".join(lines), moved, mentioned


def read_title(paths, named, jobs):
    """What rewrite() needs of the whole title: a Title, and the functions of each file. `named` are the functions
    the runtime may put a hook in the place of."""
    with concurrent.futures.ProcessPoolExecutor(jobs) as pool:
        files = dict(pool.map(parse_file, paths, chunksize=4))
    return Title([f for functions in files.values() for f in functions], named), files


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--tree", required=True)
    options = parser.parse_args()
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import direct_calls
    paths = [os.path.join(options.tree, name) for name in direct_calls.recomp_files(options.tree)]
    identifiers, addresses = direct_calls.named_tokens(direct_calls.ROOT, options.tree)
    every = [name for path in paths for name in direct_calls.functions_of(path)]
    named = {name for name in every if direct_calls.is_named(name, identifiers, addresses)}
    title, files = read_title(paths, named, min(6, os.cpu_count() or 1))
    done = [rewrite(direct_calls.read(path), title, functions)[1:] for path, functions in files.items()]
    opaque = sorted(f.name for f in title.functions.values() if f.opaque)
    print(f"{len(title.functions)} functions, {len(named)} of them named by the runtime, "
          f"{len(opaque)} not understood{': ' if opaque else ''}{' '.join(opaque[:40])}")
    print(f"{sum(m for m, _ in done)} of {sum(n for _, n in done)} uses of a register of the context are of a local")


if __name__ == "__main__":
    main()
