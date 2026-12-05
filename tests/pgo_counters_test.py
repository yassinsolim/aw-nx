#!/usr/bin/env python3
"""switch/pgo/counters.cpp and switch/pgo/pgo_check.py, on this machine: no console is needed to say the profile
the counters' runtime writes is the one LLVM reads.

    python3 tests/pgo_counters_test.py          (exit 77: clang 18 or llvm-profdata 18 is not here; nothing was checked)

A small "title" in the generated code's shape is compiled with the counting build's options (-fprofile-generate
-mllvm -disable-vp, RtlEnterCriticalSection routed through the runtime) and linked with counters.cpp and nothing
of compiler-rt; the same title is built once more the ordinary way, with compiler-rt's own runtime. Then:
  1. the writer starts at the title's first critical section, writes every period and once more when asked (also
     when asked before that), each time the whole run, through a .tmp that is gone afterwards; the program leaves
     by _exit, as the runtime does;
  2. llvm-profdata reads the file, and every function's hash and counts are the ones compiler-rt's profile of the
     same run has;
  3. a second run takes the next number, a .tmp an interrupted run left keeps its number taken, and two runs
     merged count twice;
  4. the title compiled with the merged profile takes every function's counts (the compiler's own word);
  5. pgo_check.py passes that profile, fails it when a hot function never ran, and fails it when a function's
     shape has changed since the counting;
  6. with qemu-aarch64 and an aarch64 Linux g++ here, the same program as AArch64 code writes the same counts.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COUNTERS = os.path.join(ROOT, "switch", "pgo", "counters.cpp")
PGO_CHECK = os.path.join(ROOT, "switch", "pgo", "pgo_check.py")
CHECKS = 0

TITLE = r"""// The generated code's shape: functions of (ctx, base), named by address, calling one another and an import.
#include <stdint.h>
struct PPCContext { uint64_t r3, r4; };
#define PPC_FUNC_IMPL(x) extern "C" void x(PPCContext& ctx, uint8_t* base)
extern "C" void __imp__RtlEnterCriticalSection(PPCContext& ctx, uint8_t* base);
PPC_FUNC_IMPL(__imp__sub_82000010) {
	for (uint64_t i = 0; i < ctx.r4; i++) {
		if (i % 3 == 0) ctx.r3 += i; else ctx.r3 ^= i << 1;
	}
	if (ctx.r3 == 0x123456789) __imp__RtlEnterCriticalSection(ctx, base);
}
PPC_FUNC_IMPL(__imp__sub_82000020) {
	__imp__RtlEnterCriticalSection(ctx, base);
	if (ctx.r4 > 10) __imp__sub_82000010(ctx, base); else ctx.r3 += 1;
}
PPC_FUNC_IMPL(__imp__sub_82000030) {
	ctx.r3 = ctx.r3 > 5 ? ctx.r3 * 3 : ctx.r3 + 7;
	if (ctx.r4 & 1) __imp__sub_82000020(ctx, base);
}
PPC_FUNC_IMPL(__imp__sub_82000040) {
	switch (ctx.r4 & 3) {
	case 0: ctx.r3 += 1; break;
	case 1: ctx.r3 += 2; break;
	default: ctx.r3 += 3; break;
	}
}
"""
MAIN = r"""#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
struct PPCContext { uint64_t r3, r4; };
extern "C" {
void __imp__sub_82000020(PPCContext& ctx, uint8_t* base);
void __imp__sub_82000040(PPCContext& ctx, uint8_t* base);
void __imp__RtlEnterCriticalSection(PPCContext&, uint8_t*) {}   // the runtime's
#ifdef OURS
int mw2_pgo_write(void);
#endif
}
int main(int argc, char** argv)
{
    PPCContext ctx{};
#ifdef OURS
    if (argc > 3 && mw2_pgo_write() != 0) return 4;           // asked before the title has run anything
#endif
    for (int round = 0; round < 1000; round++) {
        ctx.r4 = uint64_t(round % 50);
        __imp__sub_82000020(ctx, nullptr);
        __imp__sub_82000040(ctx, nullptr);
    }
    printf("%llu\n", (unsigned long long)ctx.r3);
    fflush(stdout);
#ifdef OURS
    if (argc > 1) usleep(useconds_t(atoi(argv[1])) * 1000);   // long enough for the periodic writes
    if (argc <= 2 && mw2_pgo_write() != 0) return 3;
    _exit(0);                                                  // no exit handler runs, as on the console
#else
    (void)argc; (void)argv;
    return 0;
#endif
}
"""
# The same title with one function's shape changed (another case in its switch).
CHANGED = TITLE.replace("\tcase 1: ctx.r3 += 2; break;\n", "\tcase 1: ctx.r3 += 2; break;\n\tcase 2: ctx.r3 += 5; break;\n")


def check(condition, what):
    global CHECKS
    CHECKS += 1
    if not condition:
        print(f"FAILED: {what}")
        sys.exit(1)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as out:
        out.write(text)


def run(*command, env=None, cwd=None):
    return subprocess.run(command, capture_output=True, text=True, env=env, cwd=cwd)


def must(*command, env=None, cwd=None):
    done = run(*command, env=env, cwd=cwd)
    check(done.returncode == 0, f"{' '.join(command[:4])} ...: {done.stderr.strip()[-800:]}")
    return done


def shown(profdata, profile):
    """name -> (hash, counts) as llvm-profdata shows a profile."""
    text = must(profdata, "show", "--all-functions", "--counts", profile).stdout
    functions, name = {}, None
    for row in text.splitlines():
        if row.startswith("  ") and not row.startswith("    ") and row.rstrip().endswith(":"):
            name = row.strip()[:-1]
            functions[name] = [None, []]
        elif name and row.startswith("    Hash:"):
            functions[name][0] = row.split()[1]
        elif name and row.startswith("    Function count:"):
            functions[name][1].append(int(row.split()[-1]))
        elif name and row.startswith("    Block counts:"):
            functions[name][1] += [int(n) for n in re.findall(r"\d+", row.split(":", 1)[1])]
    return functions


COUNTING = ["-fprofile-generate", "-mllvm", "-disable-vp"]
ROUTED = "-D__imp__RtlEnterCriticalSection=mw2_pgo_RtlEnterCriticalSection"


def main():
    clang = shutil.which("clang++-18")
    profdata = shutil.which("llvm-profdata-18")
    if not (clang and profdata and sys.platform.startswith("linux")):
        print("pgo_counters_test: clang++-18 and llvm-profdata-18 on Linux are needed: nothing was checked")
        return 77
    folder = tempfile.mkdtemp(prefix="pgo_counters_test_")
    try:
        src = os.path.join(folder, "src")
        title = os.path.join(src, "ppc_recomp.0.cpp")
        write(title, TITLE)
        write(os.path.join(src, "main.cpp"), MAIN)
        base = [clang, "-std=c++20", "-O2"]

        # The counting build with the Horizon runtime, and nothing of compiler-rt's.
        must(*base, *COUNTING, ROUTED, "-c", title, "-o", os.path.join(folder, "title.o"))
        compiled = run(*base, "-Wall", "-Wextra", "-Werror", '-DMW2_PGO_TITLE="test"', "-I", os.path.join(ROOT, "runtime"),
                       "-c", COUNTERS, "-o", os.path.join(folder, "counters.o"))
        check(compiled.returncode == 0, f"counters.cpp compiles without a warning: {compiled.stderr.strip()[-1200:]}")
        must(*base, "-DOURS", "-c", os.path.join(src, "main.cpp"), "-o", os.path.join(folder, "main.o"))
        ours = os.path.join(folder, "ours")
        must(clang, os.path.join(folder, "title.o"), os.path.join(folder, "counters.o"), os.path.join(folder, "main.o"),
             "-pthread", "-o", ours)
        symbols = must("nm", ours).stdout if shutil.which("nm") else ""
        check("__llvm_profile_write_file" not in symbols and "__llvm_profile_initialize" not in symbols,
              "compiler-rt's profile runtime is not in the program")

        # 1. The writer.
        pgo = os.path.join(folder, "card", "pgo")
        os.makedirs(os.path.dirname(pgo))
        env = dict(os.environ, MW2_PGO_DIR=pgo, MW2_PGO_PERIOD="1")
        first = run(ours, "2400", env=env)
        check(first.returncode == 0, f"the counting program runs: {first.stderr[-600:]}")
        log = first.stderr
        check("[i] pgo: this build counts what the recompiled code runs: 4 functions" in log, f"its first line: {log[:300]}")
        check(f"[i] pgo: the profile goes to {pgo}/test_1.profraw every 1 s" in log, "says where the profile goes")
        written = re.findall(r"\[i\] pgo: written (\d+): (\S+), (\d+) bytes in \d+ ms", log)
        check([w[0] for w in written] == ["1", "2", "3"], f"two writes of the period and the one asked for: {written}")
        raw1 = os.path.join(pgo, "test_1.profraw")
        check(os.listdir(pgo) == ["test_1.profraw"], f"the file, and no .tmp left: {os.listdir(pgo)}")
        check(os.path.getsize(raw1) == int(written[-1][2]) and len({w[2] for w in written}) == 1,
              "every write is the whole profile")

        # 2. The same counts as compiler-rt's runtime writes of the same run.
        reference = os.path.join(folder, "reference")
        must(*base, *COUNTING, title, os.path.join(src, "main.cpp"), "-o", reference)
        ref_raw = os.path.join(folder, "reference.profraw")
        ran = must(reference, env=dict(os.environ, LLVM_PROFILE_FILE=ref_raw))
        check(ran.stdout == first.stdout, "the two programs compute the same")
        mine, theirs = shown(profdata, raw1), shown(profdata, ref_raw)
        check(set(mine) == {"__imp__sub_82000010", "__imp__sub_82000020", "__imp__sub_82000030", "__imp__sub_82000040"},
              f"the title's four functions are in the profile: {sorted(mine)}")
        for name in sorted(mine):
            check(name in theirs and mine[name] == theirs[name],
                  f"{name}: hash and counts as compiler-rt's ({mine[name]} against {theirs.get(name)})")
        check(sum(mine["__imp__sub_82000020"][1]) > 0 and sum(mine["__imp__sub_82000040"][1]) > 0
              and sum(mine["__imp__sub_82000030"][1]) == 0, "what ran has counts and what did not has none")
        header = must(profdata, "show", raw1).stdout
        check("Instrumentation level: IR" in header and "Total functions: 4" in header, f"an IR profile: {header}")

        # 3. Runs are numbered, an interrupted run's .tmp keeps its number, and runs add up.
        second = run(ours, env=env)
        raw2 = os.path.join(pgo, "test_2.profraw")
        check(second.returncode == 0 and os.path.isfile(raw2), f"a second run writes test_2: {os.listdir(pgo)}")
        write(os.path.join(pgo, "test_3.profraw.tmp"), "cut short")
        third = run(ours, env=env)
        check(third.returncode == 0 and os.path.isfile(os.path.join(pgo, "test_4.profraw"))
              and not os.path.exists(os.path.join(pgo, "test_3.profraw")), f"a left .tmp's number is not taken: {os.listdir(pgo)}")
        silent = run(ours, "1500", "no-write", env=dict(env, MW2_PGO_PERIOD="0"))
        check(silent.returncode == 0 and "MW2_PGO_PERIOD=0: no profile is written" in silent.stderr
              and not os.path.exists(os.path.join(pgo, "test_5.profraw")), "MW2_PGO_PERIOD=0 writes nothing")
        early = run(ours, "0", "no-write", "early", env=dict(env, MW2_PGO_PERIOD="0"))
        raw5 = os.path.join(pgo, "test_5.profraw")
        check(early.returncode == 0 and "[i] pgo: written 1: " in early.stderr and os.path.isfile(raw5),
              f"asked for before the title's first critical section, the profile is written: {early.stderr[-300:]}")
        nothing_yet = shown(profdata, raw5)
        check(set(nothing_yet) == set(mine) and all(sum(counts) == 0 for _, counts in nothing_yet.values()),
              f"the four functions, none of which had run: {nothing_yet}")
        unwritable = run(ours, env=dict(env, MW2_PGO_DIR=os.path.join(folder, "no", "such", "folder")))
        check(unwritable.returncode == 3 and "[w] pgo: write 1 failed" in unwritable.stderr,
              f"a folder that cannot be written is said, and the program goes on: {unwritable.stderr[-300:]}")
        merged = os.path.join(folder, "test.profdata")
        must(profdata, "merge", "-o", merged, raw1, raw2)
        double = shown(profdata, merged)
        check(all(double[name][1] == [2 * n for n in mine[name][1]] for name in mine), "two runs merged count twice")

        # 4. The use build takes every function's counts.
        warn = ["-Wno-everything", "-Wbackend-plugin", "-mllvm", "-pgo-warn-missing-function"]
        used = must(*base, f"-fprofile-use={merged}", *warn, "-c", title, "-o", os.path.join(folder, "use.o"))
        check("hash mismatch" not in used.stderr and "no profile data" not in used.stderr,
              f"the compiler takes the profile without a word: {used.stderr[-400:]}")
        changed_title = os.path.join(folder, "changed", "ppc_recomp.0.cpp")
        write(changed_title, CHANGED)
        stale = must(*base, f"-fprofile-use={merged}", *warn, "-c", changed_title, "-o", os.path.join(folder, "stale.o"))
        check(re.findall(r"hash mismatch\) (\S+)", stale.stderr) == ["__imp__sub_82000040"],
              f"and says which function changed: {stale.stderr[-400:]}")

        # 5. pgo_check.py.
        def build_folder(name, source):
            path = os.path.join(folder, name)
            write(os.path.join(path, "compile_commands.json"), json.dumps([
                {"directory": path, "file": source,
                 "command": f"{clang} -std=c++20 -O2 -w -MD -MT x.o -MF x.o.d -o x.o -c {source}"}]))
            return path

        def checked(*arguments):
            return run(sys.executable, "-B", PGO_CHECK, "--title", "awmp17", "--profile", merged,
                       "--llvm-profdata", profdata, *arguments)

        hot = os.path.join(folder, "hot.txt")
        write(hot, "# what the console's profiler saw\nsub_82000020  14.2  Server\nsub_82000040 3.1\n")
        fresh = checked("--hot", hot, "--build", build_folder("fresh", title))
        check(fresh.returncode == 0 and "4 functions, 3 of them ran" in fresh.stdout
              and "2 of the 2 hot functions" in fresh.stdout
              and "ppc_recomp.0.cpp: 4 functions; 3 take their counts, 0 changed" in fresh.stdout,
              f"a fresh profile passes: {fresh.stdout} {fresh.stderr}")
        write(hot, "sub_82000020\nsub_82000030   # never run in the training\n")
        cold = checked("--hot", hot)
        check(cold.returncode == 1 and "sub_82000030 has no count" in cold.stderr, f"a hot function that never ran fails: {cold.stderr}")
        write(hot, "sub_82000020\nsub_82999999\n")
        absent = checked("--hot", hot)
        check(absent.returncode == 1 and "sub_82999999 is not in the profile" in absent.stderr, "so does one the profile lacks")
        write(hot, "sub_82000020\n")
        old = checked("--hot", hot, "--build", build_folder("stale", changed_title))
        check(old.returncode == 1 and "1 changed since the training (25.0 %)" in old.stdout
              and "the profile is of other code" in old.stderr, f"a changed function fails it: {old.stdout} {old.stderr}")
        lenient = checked("--hot", hot, "--build", build_folder("stale", changed_title), "--stale", "30")
        check(lenient.returncode == 0, "unless that many are allowed")
        none = run(sys.executable, "-B", PGO_CHECK, "--title", "awmp17", "--profile", merged, "--llvm-profdata", profdata,
                   "--hot", os.path.join(folder, "no-list.txt"))
        check(none.returncode == 0 and "no hot list" in none.stdout, "no hot list is said, and is not a failure")
        # --merge: the runs add up, and the function that never ran is left out of the profile, which is what
        # keeps the compiler from building it as code known never to run.
        remerged = os.path.join(folder, "again.profdata")
        again = run(sys.executable, "-B", PGO_CHECK, "--title", "awmp17", "--profile", remerged, "--llvm-profdata", profdata,
                    "--hot", hot, "--merge", raw1, raw2, os.path.join(pgo, "test_4.profraw"))
        check(again.returncode == 0 and "3 run(s) merged" in again.stdout and "3 functions ran, 1 never did" in again.stdout,
              f"--merge: {again.stdout} {again.stderr}")
        partial = shown(profdata, remerged)
        check(set(partial) == set(mine) - {"__imp__sub_82000030"}
              and all(partial[name][1] == [3 * n for n in mine[name][1]] for name in partial),
              f"three runs' counts, without the function that never ran: {partial}")

        def cold_functions(profile):
            text = must(*base, f"-fprofile-use={profile}", "-S", "-emit-llvm", title, "-o", "-").stdout
            groups = {number for number, attributes in re.findall(r"^attributes #(\d+) = \{([^}]*)\}", text, re.M)
                      if " cold " in f" {attributes} "}
            return {name for name, number in re.findall(r"^define [^@]*@(\w+)\([^)]*\)[^#\n]*#(\d+)", text, re.M)
                    if number in groups}

        check(cold_functions(merged) == {"__imp__sub_82000030"},
              f"with every function in the profile, the one that never ran is compiled cold: {cold_functions(merged)}")
        check(cold_functions(remerged) == set(), "left out of it, as without a profile")
        whole = os.path.join(folder, "whole.profdata")
        kept = run(sys.executable, "-B", PGO_CHECK, "--title", "awmp17", "--profile", whole, "--llvm-profdata", profdata,
                   "--hot", hot, "--merge", raw1, "--keep-unrun")
        check(kept.returncode == 0 and set(shown(profdata, whole)) == set(mine)
              and "the 1 that did not will be compiled for size" in kept.stdout, f"--keep-unrun keeps it: {kept.stdout}")

        # 6. The same as AArch64 code, where the tools are.
        cross, qemu = shutil.which("aarch64-linux-gnu-g++"), shutil.which("qemu-aarch64-static") or shutil.which("qemu-aarch64")
        arm = "not run (no aarch64-linux-gnu-g++ or qemu-aarch64 here)"
        if cross and qemu:
            target = ["--target=aarch64-linux-gnu"]
            objects = []
            for name, source, extra in (("title", title, COUNTING + [ROUTED]),
                                        ("counters", COUNTERS, ['-DMW2_PGO_TITLE="test"', "-I", os.path.join(ROOT, "runtime")]),
                                        ("main", os.path.join(src, "main.cpp"), ["-DOURS"])):
                objects.append(os.path.join(folder, f"arm_{name}.o"))
                must(*base, *target, *extra, "-c", source, "-o", objects[-1])
            must(cross, "-static", "-pthread", *objects, "-o", os.path.join(folder, "arm"))
            arm_pgo = os.path.join(folder, "arm_card")
            ran = run(qemu, os.path.join(folder, "arm"), env=dict(os.environ, MW2_PGO_DIR=arm_pgo, MW2_PGO_PERIOD="0"))
            check(ran.returncode == 0 and ran.stdout == first.stdout, f"the AArch64 program runs: {ran.stderr[-400:]}")
            arm_counts = shown(profdata, os.path.join(arm_pgo, "test_1.profraw"))
            check(arm_counts == mine, f"and its profile has the same hashes and counts: {arm_counts}")
            arm = "the same counts"
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    print(f"pgo_counters_test: {CHECKS} checks passed; AArch64 under qemu: {arm}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
