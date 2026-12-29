#!/usr/bin/env python3
"""tools/single_floats.py: an operation is one of single precision only where every operand is known to be a single.

1. By hand: a load, an operation, a register that is a single on one path only, one another function may have set,
   a double-precision operation, a call, a loop.
2. Made-up functions with branches and loops, compiled as generated and with their floats and run on the same
   numbers: the same results, bit for bit but for a multiply-add's one rounding (needs a C++ compiler).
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
import single_floats  # noqa: E402

CHECKS = 0


def check(condition, what):
    global CHECKS
    CHECKS += 1
    if not condition:
        print(f"single_floats_test: FAILED: {what}")
        sys.exit(1)


def function(name, *body):
    return (f"PPC_FUNC_IMPL(__imp__{name}) {{\n\tPPC_FUNC_PROLOGUE();\n"
            + "".join(f"{line}\n" if line.startswith("loc_") else f"\t{line}\n" for line in body) + "}\n\n")


def rewritten(*body, exact=False):
    new, done, asked = single_floats.rewrite(function("Body", *body), exact)
    return re.search(r"\{\n(.*)^\}$", new, re.M | re.S).group(1), done, asked


LOAD = ("temp.u32 = PPC_LOAD_U32(r9.u32 + 4);",)


def by_hand():
    new, done, asked = rewritten(*LOAD, "f1.f64 = double(temp.f32);", "f2.f64 = double(float(f1.f64 * f1.f64 + f1.f64));",
                                 "temp.f32 = float(f2.f64);", "return;")
    check("\tf2s = f1s * f1s + f1s; f2.f64 = double(f2s);\n\ttemp.f32 = f2s;\n" in new and "\tfloat f1s{}, f2s{};\n" in new,
          f"loaded, worked out and stored as singles: {new}")
    check((done, asked) == (1, 1), f"one operation of one: {done} of {asked}")

    new, done, asked = rewritten("f2.f64 = double(float(ctx.f1.f64 * ctx.f1.f64));", "f3.f64 = double(float(f2.f64 + f2.f64));",
                                 "return;")
    check("f2s = float(ctx.f1.f64 * ctx.f1.f64);" in new and "double(f2s + f2s)" in new,
          f"an argument may be any double, what was rounded is a single: {new}")
    check((done, asked) == (1, 2), f"one operation of two: {done} of {asked}")

    new, done, _ = rewritten(*LOAD, "f1.f64 = double(temp.f32);", "f1.f64 = f1.f64 * f1.f64;",
                             "f2.f64 = double(float(f1.f64 + f1.f64));", "return;")
    check(done == 0 and "f1.f64 = double(f1s) * double(f1s);" in new and "f2.f64 = double(float(f1.f64 + f1.f64));" in new,
          f"a double-precision product is a double: {new}")

    path = (*LOAD, "f1.f64 = double(temp.f32);", "if (cr6.eq) goto loc_82000010;", "f1.u64 = PPC_LOAD_U64(r3.u32 + 0);",
            "loc_82000010:", "f2.f64 = double(float(f1.f64 - f1.f64));", "return;")
    new, done, _ = rewritten(*path)
    check(done == 0 and "f1s" not in new, f"a single on one path only is none: {new}")
    new, done, _ = rewritten(*path[:3], "f1.f64 = double(float(f1.f64 + f1.f64));", *path[4:])
    check(done == 2, f"a single on both paths is one: {new}")

    around = (*LOAD, "f1.f64 = double(temp.f32);", "loc_82000010:", "f2.f64 = double(float(f1.f64 * f1.f64));", "{}",
              "if (!cr6.eq) goto loc_82000010;", "return;")
    _, done, _ = rewritten(*(line.format("f1.f64 = f2.f64;") for line in around))
    check(done == 1, "a loop that puts a single back keeps it")
    _, done, _ = rewritten(*(line.format("f1.f64 = double(r5.s64);") for line in around))
    check(done == 0, "a loop that puts a double back does not")

    called = (*LOAD, "ctx.f1.f64 = double(temp.f32);", *LOAD, "f2.f64 = double(temp.f32);", "Leaf(ctx, base);",
              "f3.f64 = double(float(ctx.f1.f64 * f2.f64));", "f4.f64 = double(float(f2.f64 * f2.f64));",
              "temp.f32 = float(f4.f64);", "return;")
    new, done, _ = rewritten(*called)
    check(done == 1 and "float(ctx.f1.f64 * double(f2s))" in new, f"a call may leave a double in the context's: {new}")

    new, _, _ = rewritten(*LOAD, "f1.f64 = double(temp.f32);", "f1.u64 = f1.u64 ^ 0x8000000000000000;",
                          "f2.u64 = f1.u64 & ~0x8000000000000000;", "f3.f64 = f1.f64 >= 0.0 ? f2.f64 : f1.f64;",
                          "f4.f64 = double(float(sqrt(f3.f64)));", "temp.f32 = float(f4.f64);", "return;")
    check("f1s = -f1s;" in new and "f2s = __builtin_fabsf(f1s);" in new and "f3s = f1s >= 0.0f ? f2s : f1s;" in new
          and "f4s = __builtin_sqrtf(f3s);" in new, f"a sign, a choice and a root of singles are ones: {new}")

    new, done, _ = rewritten(*LOAD, "f1.f64 = double(temp.f32);", "f1.s32 = 4;", "f2.f64 = double(float(f1.f64 * f1.f64));", "return;")
    check(done == 0, f"a register written in another way is none: {new}")
    new, done, _ = rewritten("something(ctx, 1);", "f2.f64 = double(float(f1.f64 * f1.f64));", "return;")
    check("f2s" not in new, f"a function that is not understood is left: {new}")


HEAD = r"""#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
union PPCRegister { uint64_t u64; int64_t s64; double f64; uint32_t u32; float f32; };
struct Flags { bool lt, gt, eq; void compare(double a, double b) { lt = a < b; gt = a > b; eq = a == b; } };
struct PPCContext { PPCRegister f1, f2, f3; };
static uint32_t in[8]; static uint32_t out[64]; static int at;
#define PPC_LOAD_U32(x) in[x]
#define PPC_STORE_U32(x, y) (out[at++ & 63] = (y))
#define PPC_FUNC_PROLOGUE() PPCRegister f1{}, f2{}, f3{}, f4{}, f5{}, f6{}, temp{}, r9{}; Flags cr6{}
#define PPC_FUNC_IMPL(x) static void x(PPCContext& ctx)
static float PPC_NEGATE_UNLESS_NAN(float v) { return v != v ? v : -v; }
static double PPC_NEGATE_UNLESS_NAN(double v) { return v != v ? v : -v; }
"""


def made_up(chance, name):
    registers = [f"f{n}" for n in range(1, 7)] + ["ctx.f1", "ctx.f2", "ctx.f3"]

    def r():
        return chance.choice(registers)

    def statement():
        kind = chance.randrange(16)
        if kind < 3:
            return [f"temp.u32 = PPC_LOAD_U32({chance.randrange(8)});", f"{r()}.f64 = double(temp.f32);"]
        if kind < 5:
            return [f"temp.f32 = float({r()}.f64);", "PPC_STORE_U32(0, temp.u32);"]
        value = {5: "double(float({}.f64 + {}.f64))", 6: "double(float({}.f64 - {}.f64))", 7: "double(float({}.f64 * {}.f64))",
                 8: "double(float({}.f64 / {}.f64))", 9: "{}.f64", 10: "double(float({}.f64))", 11: "double(float(sqrt({}.f64)))",
                 12: "{}.f64 >= 0.0 ? {}.f64 : {}.f64", 13: "{}.f64 * {}.f64"}.get(kind)
        if value:
            return [f"{r()}.f64 = {value.format(r(), r(), r())};"]
        return [f"{r()}.u64 = {r()}.u64 {chance.choice(('^ ', '& ~', '| '))}0x8000000000000000;"]

    blocks = chance.randrange(2, 6)
    body = [f"f{n}.f64 = {n}.0 / 3;" for n in range(1, 7)] + ["r9.u32 = 0;"]
    for b in range(blocks):
        body.append(f"loc_{b:08X}:")
        for _ in range(chance.randrange(2, 9)):
            body += statement()
        body.append(f"cr6.compare({r()}.f64, {r()}.f64);")
        to = chance.randrange(blocks)
        if to > b:
            body.append(f"if (cr6.{chance.choice(('lt', 'gt', 'eq'))}) goto loc_{to:08X};")
        else:
            body.append("r9.u32 = r9.u32 + 1;")
            body.append(f"if (r9.u32 < 9) goto loc_{to:08X};")
    for register in registers:
        body += [f"temp.f32 = float({register}.f64);", "PPC_STORE_U32(0, temp.u32);"]
    return function(name, *body, "return;")


def compiled(folder):
    compiler = shutil.which("clang++") or shutil.which("c++") or shutil.which("g++")
    if not sys.platform.startswith("linux") or not compiler:
        return False
    chance = random.Random(60)
    count = 150
    old = [made_up(chance, f"old{n}") for n in range(count)]
    new = [single_floats.rewrite(text.replace("__imp__old", "__imp__new"))[0] for text in old]
    check(sum(" = double(float(" in line for text in new for line in text.split("\n"))
          < sum(" = double(float(" in line for text in old for line in text.split("\n")) * 0.8, "the made-up functions have singles")
    table = ", ".join(f"{{__imp__old{n}, __imp__new{n}}}" for n in range(count))
    main = f"static void (*const pairs[][2])(PPCContext&) = {{ {table} }};\n" + r"""
int main()
{
    uint32_t state = 1;
    int bad = 0;
    for (auto& pair : pairs)
        for (int turn = 0; turn < 60; turn++) {
            for (uint32_t& word : in) {
                state = state * 1664525u + 1013904223u;
                // Numbers around one; every few turns any word at all, the denormals and infinities among them.
                word = turn % 4 ? (state & 0x807FFFFF) | ((120 + (state >> 24 & 15)) << 23) : state;
                if ((word & 0x7FFFFFFF) > 0x7F800000) word = 0x7F800000;
            }
            uint32_t kept[2][64];
            PPCContext ctx[2];
            for (int side = 0; side < 2; side++) {
                memset(out, 0, sizeof out); at = 0;
                ctx[side].f1.f64 = 1.1; ctx[side].f2.f64 = -2.3; ctx[side].f3.f64 = 1e-3;
                pair[side](ctx[side]);
                memcpy(kept[side], out, sizeof out);
            }
            // Which NaN an operation makes is the compiler's to choose, here as before.
            for (int n = 0; n < 64; n++)
                if ((kept[0][n] & 0x7FFFFFFF) > 0x7F800000 && (kept[1][n] & 0x7FFFFFFF) > 0x7F800000) kept[1][n] = kept[0][n];
            if (memcmp(kept[0], kept[1], sizeof kept[0])) { bad++; printf("function %d turn %d\n", int(&pair - pairs), turn); break; }
        }
    puts(bad ? "FAILED" : "ok");
    return bad != 0;
}
"""
    source, program = os.path.join(folder, "singles.cpp"), os.path.join(folder, "singles")
    with open(source, "w", encoding="utf-8", newline="\n") as handle:
        handle.write(HEAD + "".join(old) + "".join(new) + main)
    for level in ("-O0", "-O2"):
        done = subprocess.run([compiler, "-std=c++17", "-w", "-ffp-contract=off", level, source, "-o", program],
                              capture_output=True, text=True)
        check(done.returncode == 0, f"the made-up functions compile ({level}): {done.stderr[-900:]}")
        ran = subprocess.run([program], capture_output=True, text=True)
        check(ran.returncode == 0 and ran.stdout.strip() == "ok", f"the same results ({level}): {ran.stdout[-600:]}")
    return True


def main():
    by_hand()
    folder = tempfile.mkdtemp(prefix="single_floats_test_")
    try:
        ran = compiled(folder)
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    print(f"single_floats_test: {CHECKS} checks passed" + ("" if ran else " (nothing compiled: needs Linux and a C++ compiler)"))


if __name__ == "__main__":
    main()
