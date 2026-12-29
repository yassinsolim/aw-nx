#!/usr/bin/env python3
"""tools/local_registers.py: a register goes to a local only where no other function can see it.

1. By hand: a scratch register, an argument, a result, a register a hook may read, a call through a pointer, a
   register set on one path only, a statement the tool does not know.
2. Made-up titles of functions that call each other, with branches and loops, compiled as generated and with their
   locals and run on the same registers: the same results, memory and order of calls (needs a C++ compiler).
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import local_registers  # noqa: E402

CHECKS = 0


def check(condition, what):
    global CHECKS
    CHECKS += 1
    if not condition:
        print(f"local_registers_test: FAILED: {what}")
        sys.exit(1)


def function(name, *body):
    return (f'__attribute__((alias("__imp__{name}"))) PPC_WEAK_FUNC({name});\n'
            f"PPC_FUNC_IMPL(__imp__{name}) {{\n\tPPC_FUNC_PROLOGUE();\n" + "".join(f"\t{line}\n" for line in body) + "}\n\n")


def rewritten(folder, functions, named=()):
    """The bodies after the pass, by name; `functions` is {name: lines}."""
    text = '#include "ppc_recomp_shared.h"\n\n' + "".join(function(name, *body) for name, body in functions.items())
    path = os.path.join(folder, "ppc_recomp.0.cpp")
    with open(path, "w", encoding="utf-8", newline="\n") as out:
        out.write(text)
    _, found = local_registers.parse_file(path)
    new, _, _ = local_registers.rewrite(text, local_registers.Title(found, set(named)), found)
    return text, new, dict(re.findall(r"^PPC_FUNC_IMPL\(__imp__(\w+)\) \{\n(.*?)^\}$", new, re.M | re.S))


def by_hand(folder):
    # Main is named by the runtime: what it is given and what it leaves can be seen, what Leaf left there included.
    _, _, new = rewritten(folder, {
        "Main": ("ctx.r5.s64 = ctx.r4.s64 + 1;", "ctx.r6.s64 = 7;", "ctx.lr = 0x82000010;", "Leaf(ctx, base);", "return;"),
        "Leaf": ("ctx.r9.s64 = ctx.r3.s64 + ctx.r5.s64;", "ctx.r9.s64 = ctx.r9.s64 << 1;",
                 "ctx.r3.s64 = ctx.r9.s64;", "return;")}, named=("Main",))
    check("\tr9.s64 = r3.s64 + ctx.r5.s64;\n\tctx.r9.s64 = r9.s64 << 1;\n" in new["Leaf"],
          f"a register's first value is a local, its last can be read at the named function's end: {new['Leaf']}")
    check("\tctx.r5.s64 = ctx.r4.s64 + 1;\n\tctx.r6.s64 = 7;\n\tctx.lr = " in new["Main"] and "PPCRegister" not in new["Main"],
          f"a hook may read all a named function was given and leaves: {new['Main']}")

    # Outer is called by the title alone, and its caller reads r3 only.
    _, _, new = rewritten(folder, {
        "Main": ("ctx.r3.s64 = 1;", "Outer(ctx, base);", "PPC_STORE_U32(16, ctx.r3.u32);",
                 "ctx.r3.s64 = 0;", "ctx.r4.s64 = 0;", "ctx.r5.s64 = 0;", "ctx.r6.s64 = 0;", "ctx.r7.s64 = 0;",
                 "ctx.r8.s64 = 0;", "ctx.r9.s64 = 0;", "ctx.r10.s64 = 0;", "ctx.lr = 0;", "return;"),
        "Outer": ("ctx.r5.s64 = ctx.r3.s64 + 1;", "ctx.r6.s64 = 7;", "ctx.lr = 0x82000020;", "Leaf(ctx, base);",
                  "ctx.r7.s64 = ctx.r3.s64 + ctx.r6.s64;", "ctx.r3.s64 = ctx.r7.s64;", "return;"),
        "Leaf": ("ctx.r9.s64 = ctx.r3.s64 + ctx.r5.s64;", "ctx.r3.s64 = ctx.r9.s64;", "return;")}, named=("Main",))
    check("\tPPCRegister r9{};\n\tr9.s64 = r3.s64 + r5.s64;\n\tctx.r3.s64 = r9.s64;\n" in new["Leaf"],
          f"scratch nobody reads is a local, the result is not: {new['Leaf']}")
    check("\tctx.r5.s64 = ctx.r3.s64 + 1;\n\tr6.s64 = 7;\n\tlr = 0x82000020;\n\tLeaf(ctx, base);\n"
          "\tr7.s64 = ctx.r3.s64 + r6.s64;\n\tctx.r3.s64 = r7.s64;\n" in new["Outer"],
          f"a register the callee leaves alone lives over the call in a local, and the return address goes: {new['Outer']}")

    clear = tuple(f"ctx.r{n}.s64 = 0;" for n in range(3, 11)) + ("ctx.lr = 0;",)
    root = ("ctx.r3.s64 = 1;", "ctx.r8.s64 = 2;", "Asked(ctx, base);") + clear + ("return;",)
    _, _, new = rewritten(folder, {
        "Main": root,
        "Asked": ("ctx.r9.s64 = 1;", "ctx.r4.s64 = 2;", "PPC_CALL_INDIRECT_FUNC(ctx.ctr.u32);", "ctx.r9.s64 = 3;",
                  "PPC_STORE_U32(16, ctx.r9.u32);", "return;")}, named=("Main",))
    check("ctx.r9.s64 = 1;\n\tctx.r4.s64 = 2;" in new["Asked"] and "\tr9.s64 = 3;\n\tPPC_STORE_U32(16, r9.u32);" in new["Asked"],
          f"a call through a pointer may read every argument; behind it a register begins again: {new['Asked']}")

    _, _, new = rewritten(folder, {
        "Main": root,
        "Asked": ("if (ctx.r3.s32 == 0) goto loc_1;", "ctx.r8.s64 = 5;", "loc_1:", "PPC_STORE_U32(16, ctx.r8.u32);",
                  "return;")}, named=("Main",))
    check("PPCRegister r8 = ctx.r8;" in new["Asked"] and "\tr8.s64 = 5;\n" in new["Asked"] and "PPC_STORE_U32(16, r8.u32);" in new["Asked"],
          f"set on one path only: the local begins with what the caller left: {new['Asked']}")

    text, _, new = rewritten(folder, {
        "Main": root,
        "Asked": ("ctx.r9.s64 = 1;", "Something(&ctx);", "ctx.r9.s64 = 2;", "PPC_STORE_U32(16, ctx.r9.u32);", "return;")},
        named=("Main",))
    check(new["Asked"] in text, f"a function with a statement the tool does not know is left alone: {new['Asked']}")


HEADER = r"""#include <stdint.h>
#include <stdio.h>
union PPCRegister { uint64_t u64; int64_t s64; uint32_t u32; int32_t s32; double f64; };
struct PPCContext { PPCRegister r3, r4, r5, r6, r7, r8, r9, r10, f0, f1, f2, f3; uint64_t lr; };
static uint32_t memory[256];
static uint64_t order = 1469598103934665603ull;
#define PPC_WEAK_FUNC(x) __attribute__((weak)) void x(PPCContext& ctx, uint8_t* base)
#define PPC_FUNC_IMPL(x) extern "C" void x(PPCContext& ctx, uint8_t* base)
#define PPC_FUNC_PROLOGUE() order = (order ^ __LINE__) * 1099511628211ull
#define PPC_STORE_U32(at, value) (memory[(at) & 255] = (value))
#define PPC_LOAD_U32(at) (memory[(at) & 255])
"""


def made_up(rng, count):
    """{name: lines} of functions that each call only later ones, so that every run ends."""
    functions = {}
    for n in range(count):
        lines, labels = [], [0]

        def register():
            return f"r{rng.randint(3, 10)}"

        def statement(depth):
            kind = rng.random()
            a, b, c = register(), register(), register()
            if kind < 0.40:
                lines.append(f"ctx.{a}.s64 = ctx.{b}.s64 {rng.choice('+-^')} ctx.{c}.s64;")
            elif kind < 0.50:
                lines.append(f"ctx.{a}.u32 = ctx.{b}.u32 + {rng.randint(1, 99)};")  # sets a part of it only
            elif kind < 0.58:
                lines.append(f"ctx.{a}.u64 = PPC_LOAD_U32(ctx.{b}.u32 + {rng.randint(0, 255)});")
            elif kind < 0.66:
                lines.append(f"PPC_STORE_U32(ctx.{a}.u32 + {rng.randint(0, 255)}, ctx.{b}.u32);")
            elif kind < 0.72:
                x, y = rng.sample(range(4), 2)
                lines.append(f"ctx.f{x}.f64 = ctx.f{y}.f64 + double(ctx.{a}.s32);")
                lines.append(f"ctx.{b}.s64 = int64_t(ctx.f{x}.f64);" if rng.random() < 0.5 else f"ctx.f{y}.f64 = 1.0;")
            elif kind < 0.86 and n + 1 < count:
                lines.append(f"ctx.lr = 0x{0x82000000 + len(lines) * 4:X};")
                lines.append(f"F{rng.randint(n + 1, count - 1)}(ctx, base);")
            elif depth < 3 and kind < 0.93:
                labels[0] += 1
                label = f"loc_{n:X}{labels[0]:03X}"
                lines.append(f"if (ctx.{a}.s32 {rng.choice(('<', '==', '>'))} ctx.{b}.s32) goto {label};")
                for _ in range(rng.randint(1, 5)):
                    statement(depth + 1)
                lines.extend((f"{label}:", f"ctx.{c}.s64 = ctx.{a}.s64;"))
            elif depth == 0:
                labels[0] += 1
                label, turns = f"loc_{n:X}{labels[0]:03X}", f"turns{labels[0]}"
                lines.extend((f"for (int {turns} = 0; {turns} < 3; {turns}++) {{",))
                for _ in range(rng.randint(1, 5)):
                    statement(depth + 1)
                lines.append("}")
            elif rng.random() < 0.3:
                lines.append(f"if (ctx.{a}.s32 < ctx.{b}.s32) return;")

        for _ in range(rng.randint(3, 14)):
            statement(0)
        lines.append("return;")
        functions[f"F{n}"] = lines
    return functions


def main_of(roots):
    return ("int main()\n{\n    for (uint64_t seed = 1; seed < 40; seed++) {\n        PPCContext ctx{};\n"
            "        for (int i = 0; i < 256; i++) memory[i] = uint32_t((seed * 31 + i) * 2654435761u >> 7);\n"
            "        PPCRegister* r = &ctx.r3;\n        for (int i = 0; i < 8; i++) r[i].u64 = (seed * 7 + i) * 0x9E3779B97F4A7C15ull >> (seed % 3 * 24);\n"
            + "".join(f"        {name}(ctx, nullptr);\n" for name in roots)
            + "        uint64_t sum = order;\n        for (int i = 0; i < 256; i++) sum = (sum ^ memory[i]) * 1099511628211ull;\n"
              "        for (int i = 0; i < 8; i++) sum = (sum ^ r[i].u64) * 1099511628211ull;\n"
              '        printf("%016llx\\n", (unsigned long long)(sum ^ ctx.f0.u64 ^ ctx.lr));\n    }\n}\n')


def run_made_up(folder):
    compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
    if not compiler or not sys.platform.startswith("linux"):
        return 0
    moved = 0
    for seed in range(12):
        rng = random.Random(seed)
        functions = made_up(rng, 40)
        # The first is called from main, as from the runtime; another is one a hook may take the place of.
        named = {"F0", f"F{rng.randint(1, 39)}"}
        text, new, _ = rewritten(folder, functions, named)
        moved += len(re.findall(r"^\tPPCRegister \w+", new, re.M))
        declared = "".join(f'extern "C" void __imp__{name}(PPCContext&, uint8_t*); void {name}(PPCContext&, uint8_t*);\n'
                           for name in functions)
        printed = []
        for which, code in (("generated", text), ("locals", new)):
            # The order of calls is kept by line number: the declarations of the locals must not move the lines.
            code = re.sub(r"\n\t((?:PPCRegister|uint64_t) \w+(?:\{\}| = ctx\.\w+);)", r" \1", code)
            code = re.sub(r"__attribute__\(\(alias\(\"\w+\"\)\)\) PPC_WEAK_FUNC\((\w+)\);",
                          r"void \1(PPCContext& ctx, uint8_t* base) { __imp__\1(ctx, base); }", code)
            code = code.replace('#include "ppc_recomp_shared.h"\n', HEADER + declared)
            source, program = os.path.join(folder, which + ".cpp"), os.path.join(folder, which)
            with open(source, "w", encoding="utf-8", newline="\n") as out:
                out.write(code + main_of(["F0"]))
            done = subprocess.run([compiler, "-std=c++17", "-O1", "-w", "-fwrapv", source, "-o", program],
                                  capture_output=True, text=True)
            check(done.returncode == 0, f"title {seed} ({which}) compiles: {done.stderr[-600:]}")
            printed.append(subprocess.run([program], capture_output=True, text=True).stdout)
        check(printed[0].count("\n") == 39 and printed[0] == printed[1], f"title {seed}: the same with its locals")
    check(moved > 300, f"the made-up titles have locals to be wrong about: {moved}")
    return moved


def main():
    folder = tempfile.mkdtemp(prefix="local_registers_test_")
    try:
        by_hand(folder)
        moved = run_made_up(folder)
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    print(f"local_registers_test: {CHECKS} checks passed"
          + (f"; {moved} locals in made-up titles" if moved else "; the made-up titles were not run"))


if __name__ == "__main__":
    main()
