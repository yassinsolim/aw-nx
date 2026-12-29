#!/usr/bin/env python3
"""Floating-point registers that hold a single-precision number, worked out in single precision (the Switch build).

A PowerPC register holds a double, and a single-precision instruction leaves its result there widened. XenonRecomp
writes just that,

    f13.f64 = double(float(f12.f64 * f11.f64 + f0.f64));

so a compiler works in double, narrows, and widens again for the next line: two conversions around every operation
of a title that uses hardly anything but single precision. Where every operand is known to hold a single, the same
line is one single-precision operation:

    f13s = f12s * f11s + f0s; f13.f64 = double(f13s);

This follows each function's statements and keeps, for each register, whether what it holds came from a
single-precision load, operation or conversion on every way there; such a register gets a float of the same value
beside it. The double is still written, for whoever reads it as one; where nobody does, the compiler drops it.

The results: a sum, a difference, a product, a quotient and a square root of singles rounded to double and then to
single are the ones rounded once, always. A multiply-add is rounded once here, as the console does, and was rounded
twice (to double, then to single): the last bit differs where the double landed on the middle of two singles.

tools/direct_calls.py --singles runs this over its copies, after tools/local_registers.py.
"""
import re

import local_registers

F = r"(?:ctx\.)?f\d+"
TOKEN = re.compile(rf"(?<![\w.])({F})\.\w+")
READ = re.compile(rf"(?<![\w.&])({F})\.f64\b")
TARGET = re.compile(rf"^({F})\.(\w+) = (.*);$")
LOADED = "double(temp.f32)"
SINGLE = re.compile(r"^double\(float\((.*)\)\)$")
MOVED = re.compile(rf"^({F})\.f64$")
CHOSEN = re.compile(rf"^({F})\.f64 >= 0\.0 \? ({F})\.f64 : ({F})\.f64$")
SIGN = re.compile(rf"^({F})\.u64 (\^|&|\|) (~?)0x8000000000000000$")
STORED = re.compile(rf"^temp\.f32 = float\(({F})\.f64\);$")
# What an operation of single precision may be made of: nothing else is narrowed.
SUM = re.compile(rf"^(?:PPC_NEGATE_UNLESS_NAN\({F}\.f64 \* {F}\.f64 [-+] {F}\.f64\)|{F}\.f64(?: [-+*/] {F}\.f64)?"
                 rf"|{F}\.f64 \* {F}\.f64 [-+] {F}\.f64|sqrt\({F}\.f64\))$")
# A statement that reads its registers and sets none of them.
READER = re.compile(rf"^(?:cr\d\.compare\(|temp\.\w+ = |ctx\.fpscr\.storeFromGuest\(|PPC_\w*STORE_\w+\()")
CONTEXT = re.compile(r"\bctx\b(?!\.\w)")


def shadow(register):
    return register.replace("ctx.", "ctx_") + "s"


def gives(s, single):
    """What a statement does to the registers known to hold a single: (the one it sets, or None, whether that is
    one now, the others it may change)."""
    m = TARGET.match(s)
    if m:
        register, part, value = m.groups()
        others = {t for t in TOKEN.findall(value) if "&" + t in value.replace("load_sd(&", "")}
        if part == "f64":
            if value == LOADED or SINGLE.match(value):
                return register, True, others
            if (v := MOVED.match(value)):
                return register, v.group(1) in single, others
            if (v := CHOSEN.match(value)):
                return register, v.group(2) in single and v.group(3) in single, others
        elif part == "u64" and (v := SIGN.match(value)) and (v.group(2) == "&") == bool(v.group(3)):
            return register, v.group(1) in single, others
        return register, False, others
    if READER.match(s) and "&" not in s:
        return None, False, set()
    return None, False, set(TOKEN.findall(s))


def after(s, single):
    """`single`, the registers that hold one, after the statement s."""
    if CONTEXT.search(s):
        single = {r for r in single if not r.startswith("ctx.")}
    if ".f" not in s and not s.startswith("f") and "&f" not in s and " f" not in s:
        return single
    register, now, lost = gives(s, single)
    if lost:
        single = single - lost
    if register and (register in single) != now:
        single = single | {register} if now else single - {register}
    return single


def narrowed(s, single, used, exact):
    """The statement with the floats beside the registers, and the register whose float it sets. `used` gathers
    the floats read. exact: worked out in double as before, to compare the two (tests)."""
    def of(register):
        used.add(register)
        return shadow(register)

    def doubles(value):
        return READ.sub(lambda m: f"double({of(m.group(1))})" if m.group(1) in single else m.group(0), value)

    if (m := STORED.match(s)):
        return (f"temp.f32 = {of(m.group(1))};" if m.group(1) in single else s), None
    m = TARGET.match(s)
    if not m:
        return doubles(s), None
    register, part, value = m.groups()
    _, now, _ = gives(s, single)
    if not now:
        return f"{register}.{part} = {doubles(value)};", None
    if value == LOADED:
        new = "temp.f32"
    elif (v := SINGLE.match(value)):
        inner = v.group(1)
        operands = READ.findall(inner)
        if not exact and SUM.match(inner) and all(r in single for r in operands):
            new = READ.sub(lambda m: of(m.group(1)), inner).replace("sqrt(", "__builtin_sqrtf(")
        elif MOVED.match(inner) and inner[:-4] in single:
            new = of(inner[:-4])
        else:
            new = f"float({doubles(inner)})"
    elif (v := MOVED.match(value)):
        new = of(v.group(1))
    elif (v := CHOSEN.match(value)):
        condition = f"{of(v.group(1))} >= 0.0f" if v.group(1) in single else f"{v.group(1)}.f64 >= 0.0"
        new = f"{condition} ? {of(v.group(2))} : {of(v.group(3))}"
    else:
        v = SIGN.match(value)
        new = {"^": "-{}", "&": "__builtin_fabsf({})", "|": "-__builtin_fabsf({})"}[v.group(2)].format(of(v.group(1)))
    return f"{shadow(register)} = {new}; {register}.f64 = double({shadow(register)});", register


def one(lines, name, exact):
    """A function's lines, narrowed in place; how many of its single-precision operations are ones now, and how
    many it has."""
    asked = sum(1 for line in lines if " = double(float(" in line)
    if not asked:
        return 0, 0
    f = local_registers.parse(name, lines, 0)
    if f.opaque or f.prologue < 0:
        return 0, asked
    text = [lines[n].strip() for n in f.at]
    text = [s if (cut := s.find("; //")) < 0 else s[:cut + 1] for s in text]
    spans, following = local_registers.blocks_of(f)
    known = [None] * (len(spans) + 1)       # None: nothing gets there, as far as is known
    known[0] = frozenset()
    todo = [0]
    while todo:
        b = todo.pop()
        if b == len(spans):
            continue
        single = known[b]
        for n in range(*spans[b]):
            single = after(text[n], single)
        for t in following[b]:
            new = frozenset(single) if known[t] is None else known[t] & single
            if new != known[t]:
                known[t] = new
                todo.append(t)
    changed, used = {}, set()
    for b, span in enumerate(spans):
        single = known[b]
        if single is None:
            continue
        for n in range(*span):
            if TOKEN.search(text[n]):
                changed[n] = narrowed(text[n], single, used, exact)
            single = after(text[n], single)
    count = 0
    for n, (new, register) in changed.items():
        if register is not None and register not in used:
            # Nobody asks for this one's float.
            at = new.index("; ")
            value = new[len(shadow(register)) + 3:at]
            new = f"{register}.f64 = double({value});"
        if new != text[n]:
            count += " = double(float(" in text[n] and "= float(" not in new and "double(float(" not in new
            line = lines[f.at[n]]
            lines[f.at[n]] = line.replace(text[n], new, 1)
    if used:
        lines[f.prologue] += "\n\tfloat " + ", ".join(f"{shadow(r)}{{}}" for r in sorted(used)) + ";"
    return count, asked


def rewrite(text, exact=False):
    """One generated file, its operations of single precision made ones where that is known to be right; how many
    were, and how many there are."""
    lines = text.split("\n")
    done = asked = n = 0
    out = []
    while n < len(lines):
        out.append(lines[n])
        m = local_registers.START.match(lines[n])
        n += 1
        if not m:
            continue
        first = n
        while lines[n] != "}":
            n += 1
        body = lines[first:n]
        some, all_ = one(body, m.group(1), exact)
        done += some
        asked += all_
        out += body
    return "\n".join(out), done, asked
