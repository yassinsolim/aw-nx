#!/usr/bin/env python3
"""A console's profile of the recompiled code, merged and looked at before a build takes it (the Switch build).

A library built with PGO=generate (switch/build_ppc.sh) counts how often every branch of the recompiled code runs
and writes the counts to the SD card as the game goes (switch/pgo/counters.cpp: sdmc:/aw-nx/pgo/<title>_<n>.profraw,
one file a run). PGO=use builds with switch/pgo/<title>.profdata, which this makes of those files and checks.

    switch/pgo/pgo_check.py --title awmp17 --merge awmp17_1.profraw [awmp17_2.profraw ...]
        llvm-profdata merges the runs (their counts add up) into switch/pgo/awmp17.profdata, without the functions
        that never ran (below), and then checks it
    switch/pgo/pgo_check.py --title awmp17 [--profile FILE] [--hot FILE] [--build FOLDER] [--files N|all]

A function that never ran in the training is left out of the merged profile (--keep-unrun keeps it). LLVM compiles
a function whose profile is all zeros as one known never to run: for size, out of the way, never inlined. A training
is a few minutes of a few scenes and the title is far larger, so what it did not reach is compiled as it would be
without a profile instead, which is what GCC's -fprofile-partial-training does and how bo2-360-nx builds. Inside a
function that did run, the branches not taken are still the profile's.

What is checked, and what fails (exit 1):
  1. The profile reads; how many functions it has. None fails.
  2. The hot functions ran. switch/pgo/hot_<title>.txt lists the functions a console's sampling profiler found
     the measured scene's time in. A hot function without a count means the training played something else than
     what is measured: the build would have no profile for the very code the frame rate depends on. One fails.
  3. With --build, the profile is of this code. A function's counts are found by its name and dropped, without a
     word in a build that compiles with -w, when the function's shape is no longer what was counted (the tree made
     again, another hook list, other options, another compiler). This compiles N of the generated files (3: the
     ones with the most hot functions; all: every one) exactly as FOLDER's build does (its compile_commands.json)
     with the profile and the compiler's word on it, and counts the functions whose counts were dropped. More
     than --stale percent of a file's functions (5) fails: train again (PGO=generate), or build what was counted.
     FOLDER is a recompiled library's build folder with the DIRECT and LTO the profile was counted with, built at
     least once: out/switch-ppc-awmp17-direct-lto-pgogen, or -pgo.

bo2-360-nx's tools/pgo_check.py (GPL-3.0, at dd18996) asks the third question of GCC's profiles, by compiling one
generated file with the profile and reading GCC's dump; the hot list and the merge are ours.
"""
import argparse
import concurrent.futures
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TITLES = ("aw", "awmp", "awmp17")


def tool(asked, name):
    """llvm-profdata as Ubuntu names it (llvm-profdata-18) or as an LLVM release does."""
    for candidate in ([asked] if asked else []) + [f"{name}-18", name]:
        found = shutil.which(candidate)
        if found:
            return found
    sys.exit(f"pgo_check: {name} is not on the PATH (Ubuntu: the llvm-18 package); name it with --{name}")


def run(command):
    done = subprocess.run(command, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"pgo_check: {os.path.basename(command[0])} {command[1]} failed:\n" + done.stderr.strip()[-2000:])
    return done


def without_unrun(text):
    """A text profile without the records whose counts are all zero. Returns it and (kept, left out)."""
    out, record, counting, ran, kept, dropped = [], [], False, False, 0, 0

    def close():
        nonlocal record, kept, dropped
        if record:
            if ran:
                out.extend(record)
                out.append("")
                kept += 1
            else:
                dropped += 1
        record = []

    for line in text.split("\n"):
        if not record:
            if not line or line.startswith(("#", ":")):
                if line:
                    out.append(line)       # the profile's own first lines (":ir")
                continue
            record, counting, ran = [line], False, False
            continue
        if not line:
            close()
            continue
        record.append(line)
        if line.startswith("#"):
            counting = line == "# Counter Values:"
        elif counting and line.strip("0"):
            ran = True
    close()
    return "\n".join(out) + "\n", kept, dropped


def merge(profdata, raws, out, keep_unrun):
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    scratch = tempfile.mkdtemp(prefix="pgo_merge_")
    try:
        whole = os.path.join(scratch, "whole.proftext")
        done = run([profdata, "merge", "--text", "-o", whole] + raws)
        if done.stderr.strip():
            print(done.stderr.strip()[-2000:], file=sys.stderr)
        if keep_unrun:
            run([profdata, "merge", "-o", out, whole])
            print(f"pgo_check: {len(raws)} run(s) merged into {out}, the functions that never ran kept in it")
            return
        with open(whole, encoding="utf-8") as source:
            text, kept, dropped = without_unrun(source.read())
        part = os.path.join(scratch, "ran.proftext")
        with open(part, "w", encoding="utf-8", newline="\n") as target:
            target.write(text)
        run([profdata, "merge", "-o", out, part])
        print(f"pgo_check: {len(raws)} run(s) merged into {out}: {kept} functions ran, {dropped} never did and "
              "are left out (the build compiles those as it would without a profile)")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def functions_of(profdata, profile):
    """name -> (hash, the largest of its counts), and the profile's own summary lines."""
    text = run([profdata, "show", "--all-functions", "--counts", profile]).stdout
    functions, summary = {}, []
    name = None
    for row in text.splitlines():
        if row.startswith("  ") and not row.startswith("    ") and row.rstrip().endswith(":"):
            name = row.strip()[:-1]
            functions[name] = [0, 0]
        elif name and row.startswith("    Hash:"):
            functions[name][0] = int(row.split()[1], 16)
        elif name and row.startswith("    Function count:"):
            functions[name][1] = max(functions[name][1], int(row.split()[-1]))
        elif name and row.startswith("    Block counts:"):
            counts = [int(n) for n in re.findall(r"\d+", row.split(":", 1)[1])]
            functions[name][1] = max([functions[name][1]] + counts)
        elif not row.startswith(" ") and ":" in row and not row.startswith("Counters"):
            name = None
            summary.append(row.strip())
    return functions, summary


def profile_name(function):
    """A hot list names a function as the title does; the profile has its definition's name."""
    return function if function.startswith("__imp__") else "__imp__" + function


def read_hot(path):
    hot = []
    with open(path, encoding="utf-8") as source:
        for row in source:
            row = row.split("#", 1)[0].split()
            if row:
                hot.append(row[0])
    return hot


def compile_check(clang_command, source, profile, scratch):
    """One generated file compiled as the build does, with the profile; the compiler's word on each function."""
    words = shlex.split(clang_command)
    kept, skip = [], 0
    for index, word in enumerate(words):
        if skip:
            skip -= 1
            continue
        if word in ("-o", "-MF", "-MT", "-MQ"):
            skip = 1
            continue
        if word in ("-w", "-MD", "-MMD", "-c") or word.startswith(("-fprofile-use", "-fprofile-generate",
                                                                   "-fprofile-instr", "-D__imp__RtlEnter")):
            continue
        if word == "-mllvm" and index + 1 < len(words) and words[index + 1] == "-disable-vp":
            skip = 1
            continue
        if word == source:
            continue
        kept.append(word)
    out = os.path.join(scratch, os.path.basename(source) + ".o")
    command = kept + [f"-fprofile-use={profile}", "-Wno-everything", "-Wbackend-plugin", "-mllvm",
                      "-pgo-warn-missing-function", "-mllvm", "-no-pgo-warn-mismatch-comdat-weak=false",
                      "-c", source, "-o", out]
    done = subprocess.run(command, capture_output=True, text=True)
    try:
        os.remove(out)
    except OSError:
        pass
    if done.returncode:
        return None, done.stderr.strip()[-1500:]
    changed = set(re.findall(r"function control flow change detected \(hash mismatch\) (\S+)", done.stderr))
    absent = set(re.findall(r"no profile data available for function (\S+)", done.stderr))
    return (changed, absent), ""


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--title", required=True, choices=TITLES)
    parser.add_argument("--merge", nargs="+", metavar="PROFRAW", help="the console's files, to be merged first")
    parser.add_argument("--keep-unrun", action="store_true",
                        help="with --merge: keep the functions that never ran (the build then compiles them for size)")
    parser.add_argument("--profile", help="the merged profile (default switch/pgo/<title>.profdata)")
    parser.add_argument("--hot", help="the hot functions' list (default switch/pgo/hot_<title>.txt, when there is one)")
    parser.add_argument("--build", help="a recompiled library's build folder: is the profile of this code?")
    parser.add_argument("--files", default="3", help="how many generated files --build compiles (3), or all")
    parser.add_argument("--stale", type=float, default=5.0, help="percent of a file's functions that may have changed")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--llvm-profdata", dest="profdata")
    args = parser.parse_args()

    profdata = tool(args.profdata, "llvm-profdata")
    profile = os.path.abspath(args.profile or os.path.join(HERE, f"{args.title}.profdata"))
    if args.merge:
        merge(profdata, args.merge, profile, args.keep_unrun)
    if not os.path.isfile(profile):
        sys.exit(f"pgo_check: no profile at {profile} (--merge the console's .profraw files)")
    failed = False

    # 1. What the profile holds.
    functions, summary = functions_of(profdata, profile)
    ran = {name for name, (_, most) in functions.items() if most > 0}
    unrun = len(functions) - len(ran)
    print(f"pgo_check: {profile}: {len(functions)} functions, {len(ran)} of them ran in the training"
          + (f"; the {unrun} that did not will be compiled for size, as code known never to run" if unrun else ""))
    for row in summary:
        if row.startswith(("Instrumentation level", "Maximum function count", "Maximum internal block count")):
            print(f"  {row}")
    if not ran:
        print("pgo_check: no function ran: this is not a training run's profile", file=sys.stderr)
        failed = True

    # 2. The hot functions ran.
    hot_path = args.hot or os.path.join(HERE, f"hot_{args.title}.txt")
    hot = []
    if os.path.isfile(hot_path):
        hot = read_hot(hot_path)
        cold = [name for name in hot if profile_name(name) not in ran]
        print(f"pgo_check: {len(hot) - len(cold)} of the {len(hot)} hot functions of {os.path.basename(hot_path)} "
              "ran in the training")
        for name in cold:
            why = "has no count" if profile_name(name) in functions else "is not in the profile"
            print(f"  {name} {why}", file=sys.stderr)
        if cold:
            print("pgo_check: the training did not run what the measured scene spends its time in: train again on "
                  "that scene", file=sys.stderr)
            failed = True
    else:
        most = sorted(ran, key=lambda name: -functions[name][1])[:10]
        print(f"pgo_check: no hot list for {args.title} ({hot_path}); the functions with the largest counts: "
              + ", ".join(most))

    # 3. The profile is of this code.
    if args.build:
        commands_path = os.path.join(args.build, "compile_commands.json")
        if not os.path.isfile(commands_path):
            sys.exit(f"pgo_check: {commands_path} is missing: configure the folder (switch/build_ppc.sh)")
        with open(commands_path, encoding="utf-8") as source:
            entries = [entry for entry in json.load(source)
                       if re.fullmatch(r"ppc_recomp\.\d+\.cpp", os.path.basename(entry["file"]))]
        if not entries:
            sys.exit(f"pgo_check: {commands_path} compiles no ppc_recomp.*.cpp")
        defined = {}
        for entry in entries:
            if not os.path.isfile(entry["file"]):
                sys.exit(f"pgo_check: {entry['file']} is not there: build the folder once (switch/build_ppc.sh "
                         "makes the copies with direct calls)")
            with open(entry["file"], encoding="utf-8") as source:
                defined[entry["file"]] = set(re.findall(r"^PPC_FUNC_IMPL\((\w+)\)", source.read(), re.M))
        wanted = {profile_name(name) for name in hot}
        order = sorted(entries, key=lambda entry: (-len(defined[entry["file"]] & (wanted or ran)), entry["file"]))
        chosen = order if args.files == "all" else order[:max(1, int(args.files))]
        scratch = tempfile.mkdtemp(prefix="pgo_check_")
        try:
            with concurrent.futures.ThreadPoolExecutor(max(1, args.jobs)) as pool:
                results = list(pool.map(
                    lambda entry: compile_check(entry.get("command") or shlex.join(entry["arguments"]),
                                                entry["file"], profile, scratch), chosen))
        finally:
            shutil.rmtree(scratch, ignore_errors=True)
        total = changed_total = counted_total = 0
        stale = False
        for entry, (result, error) in zip(chosen, results):
            name = os.path.basename(entry["file"])
            if result is None:
                sys.exit(f"pgo_check: {name} did not compile as the build compiles it:\n{error}")
            changed, absent = result
            here = defined[entry["file"]]
            counted = len((here & ran) - changed)
            share = 100.0 * len(changed) / max(1, len(here))
            print(f"  {name}: {len(here)} functions; {counted} take their counts, {len(changed)} changed since "
                  f"the training ({share:.1f} %), {len(absent)} are not in the profile")
            total += len(here)
            changed_total += len(changed)
            counted_total += counted
            stale = stale or share > args.stale
        print(f"pgo_check: {len(chosen)} of {len(entries)} generated files compiled with the profile: "
              f"{counted_total} of {total} functions take counts, {changed_total} have changed since the training")
        if stale:
            print("pgo_check: the profile is of other code than this tree, hook list or options: train again "
                  "(PGO=generate), or build with what it was counted with", file=sys.stderr)
            failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
