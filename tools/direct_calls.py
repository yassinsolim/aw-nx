#!/usr/bin/env python3
"""Direct calls between the recompiled functions that nothing hooks (the Switch build).

XenonRecomp writes every function of the title as __imp__sub_X and gives it its public name by a weak alias,

    __attribute__((alias("__imp__sub_X"))) PPC_WEAK_FUNC(sub_X);

so that the runtime replaces a function by defining sub_X itself (GUEST_HOOK(T_x), the address from
runtime/title.h). Every call the generated code makes is to sub_X, and a compiler never inlines a call of a weak
symbol, in the same file or at the link: another definition may take its place. So no function of the title is
ever inlined into another, whatever the optimiser is given.

This writes a copy of the tree's ppc_recomp.*.cpp in which, for every function the runtime does not name,

    sub_X(ctx, base);                                  is   __imp__sub_X(ctx, base);
    __attribute__((alias(...))) PPC_WEAK_FUNC(sub_X);  is   __attribute__((alias(...))) PPC_FUNC(sub_X);

the same function, called by the name nothing can replace, and its public name a strong alias of it, so the
function table (ppc_func_mapping.cpp) and the runtime's own calls of it reach it as before. A function the runtime
names keeps its weak alias and every call of it still goes through that: a hook is reached exactly as it was.
The tree itself is not changed (the desktop and Android builds read it too, and have hooks of their own).

Which functions the runtime names: every recompiled function whose name is an identifier in the runtime's
sources, or whose address (sub_82450EF8: 82450EF8) stands there as a hexadecimal number, with or without 0x, in
any case. That is how the runtime writes them (runtime/title.h: "#define T_Com_Error 82450EF8", pasted onto sub_
by GUEST_HOOK, GUEST_FUNC and GUEST_ORIG), and it takes in the hooks built from pieces (a macro that passes its
argument on to GUEST_HOOK) and the ones behind a build option or another title's block without reading the
preprocessor's mind. It names too many (a function the runtime only calls, an address another title's block
happens to share, a constant): those lose their inlining and nothing else. Comments do not count, since they
cite addresses freely. The sources read are runtime/, launcher/ and switch/ (C, C++ and assembly with their
headers, and the CMake files, which can define a name on a command line) and the tree's own files beside the
generated code (stubs_generated.cpp).

What keeps a hook from being missed:
  - the strong alias. A hook of a function this did not keep weak is a second definition of sub_X, and the
    program does not link: a library made before a hook was added cannot be linked with the runtime that has it.
  - --library LIB --objects DIR: every recompiled function the runtime's objects define must be a weak symbol of
    the library (switch/build.sh runs it on every build that has direct calls, for a plainer message than the
    linker's).
  - tests/direct_calls_test.py: every way the runtime's sources define a guest function is one this reads.

    tools/direct_calls.py --tree ppc_aw_mp_tu17 --out out/switch-ppc-awmp17-direct/direct
    tools/direct_calls.py --tree ppc_aw_mp_tu17 --named
    tools/direct_calls.py --library out/switch-ppc-awmp17-direct/libppc_awmp17.a --objects out/switch-awmp17-direct

The idea, and reading addresses rather than hook macros, are tools/direct_calls.py of bo2-360-nx
(https://github.com/AlvaroEPena/bo2-360-nx at dd18996, GPL-3.0), which rewrites its generated tree in place and
keeps the alias weak; see THIRD_PARTY.md.
"""
import argparse
import concurrent.futures
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Where the Switch programs' own sources are, from the repository's root.
SCAN = ("runtime", "launcher", "switch")
C_FAMILY = (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".inc", ".inl", ".S", ".s")
BUILD_FILES = (".cmake",)
# The generated code names every function by nature: it is what is rewritten, not what is read.
GENERATED = re.compile(r"ppc_recomp\.\d+\.cpp|ppc_func_mapping\.cpp|ppc_recomp_shared\.h")

# A comment, or a literal that may hold what looks like one. Tried in this order at each place, so a "//" inside
# a string is the string's.
LEXEME = re.compile(
    r"""//[^\n]*(?:\\\n[^\n]*)*        # a line comment, with its continuation lines
      | /\*.*?\*/                      # a block comment
      | R"([^()\\\s]{0,16})\(.*?\)\1"  # a raw string
      | "(?:\\.|[^"\\\n])*"            # a string
      | '(?:\\.|[^'\\\n])*'            # a character
    """, re.S | re.X)
IDENTIFIER = re.compile(r"[A-Za-z_]\w*")
# 82450EF8, 0x82450EF8, 0x82450ef8u: eight hexadecimal digits standing alone.
ADDRESS = re.compile(r"(?<![0-9A-Za-z_])(?:0[xX])?([0-9A-Fa-f]{8})[uUlL]{0,3}(?![0-9A-Za-z_])")
# The same after sub_, for a name written in another case than the generated code's.
SUB_ADDRESS = re.compile(r"sub_([0-9A-Fa-f]{8})(?![0-9A-Za-z_])")

ALIAS = re.compile(r'^__attribute__\(\(alias\("__imp__(\w+)"\)\)\) PPC_WEAK_FUNC\((\w+)\);[ \t]*$', re.M)
# The two lines this rewrites: a function's alias, and a call, which the recompiler writes as a statement of
# its own.
LINE = re.compile(
    r'^(?:(?P<alias>__attribute__\(\(alias\("__imp__(?P<target>\w+)"\)\)\) )PPC_WEAK_FUNC\((?P<name>\w+)\);'
    r"|(?P<indent>[ \t]*)(?P<callee>[A-Za-z_]\w*)\(ctx, base\);)[ \t]*$", re.M)


class Unknown(Exception):
    """The tree, or the library, has a form this does not know: nothing may be rewritten on a guess."""


def strip_comments(text):
    """C and C++ comments out (a space each), literals kept."""
    def keep(match):
        lexeme = match.group(0)
        if lexeme.startswith("//") or lexeme.startswith("/*"):
            return " " + "\n" * lexeme.count("\n")
        return lexeme
    return LEXEME.sub(keep, text)


def scan_files(root, tree):
    """The sources whose names count, each with whether it is C-family (comments to be taken out)."""
    for folder in SCAN:
        for directory, _, names in os.walk(os.path.join(root, folder)):
            for name in sorted(names):
                if name.endswith(C_FAMILY):
                    yield os.path.join(directory, name), True
                elif name.endswith(BUILD_FILES) or name == "CMakeLists.txt":
                    yield os.path.join(directory, name), False
    if tree:
        for name in sorted(os.listdir(tree)):
            if name.endswith(C_FAMILY) and not GENERATED.fullmatch(name):
                yield os.path.join(tree, name), True


def named_tokens(root=ROOT, tree=None):
    """Every identifier and every eight-digit hexadecimal number (upper case) in the runtime's sources."""
    identifiers, addresses = set(), set()
    for path, c_family in scan_files(root, tree):
        with open(path, encoding="utf-8", errors="replace") as source:
            text = source.read()
        if c_family:
            text = strip_comments(text)
        identifiers.update(IDENTIFIER.findall(text))
        addresses.update(digits.upper() for digits in ADDRESS.findall(text))
        addresses.update(digits.upper() for digits in SUB_ADDRESS.findall(text))
    return identifiers, addresses


def is_named(function, identifiers, addresses):
    if function in identifiers:
        return True
    return bool(re.fullmatch(r"sub_[0-9A-Fa-f]{8}", function)) and function[4:].upper() in addresses


def recomp_files(tree):
    files = [name for name in os.listdir(tree) if re.fullmatch(r"ppc_recomp\.\d+\.cpp", name)]
    if not files:
        raise Unknown(f"{tree} has no ppc_recomp.*.cpp")
    return sorted(files, key=lambda name: int(name.split(".")[1]))


def read(path):
    with open(path, encoding="utf-8", newline="") as source:
        return source.read()


def functions_of(path):
    """The functions one generated file defines: its alias lines, each of which must be one this knows."""
    text = read(path)
    found = ALIAS.findall(text)
    if len(found) != text.count("PPC_WEAK_FUNC("):
        raise Unknown(f"{path}: {text.count('PPC_WEAK_FUNC(')} uses of PPC_WEAK_FUNC, {len(found)} of them the "
                      "alias line this knows")
    for target, name in found:
        if target != name:
            raise Unknown(f"{path}: {name} is an alias of __imp__{target}")
    return [name for _, name in found]


def rewrite(text, functions, kept, where="the tree"):
    """One generated file with its direct calls. Returns the text and (aliases, direct calls, calls left)."""
    counts = [0, 0, 0]

    def line(match):
        name = match.group("name")
        if name is not None:
            counts[0] += 1
            if name in kept:
                return match.group(0)
            return f"{match.group('alias')}PPC_FUNC({name});"
        callee = match.group("callee")
        if callee in functions:
            if callee in kept:
                counts[2] += 1
                return match.group(0)
            counts[1] += 1
            return f"{match.group('indent')}__imp__{callee}(ctx, base);"
        if callee.startswith("__imp__") and callee[7:] in functions:
            # Already direct (a tree somebody rewrote): right only where nothing hooks the function.
            if callee[7:] in kept:
                raise Unknown(f"{where}: {callee[7:]}, which the runtime names, is called as {callee}")
            counts[1] += 1
        return match.group(0)

    new = LINE.sub(line, text)
    # Every mention of a recompiled function must be one of the lines above: its alias (twice: the string and
    # the name), its definition, or a call. Anything else (its address taken, a call inside an expression) is a
    # use this cannot vouch for.
    mentions = sum(1 for token in IDENTIFIER.findall(text)
                   if token in functions or (token.startswith("__imp__") and token[7:] in functions))
    expected = 3 * counts[0] + counts[1] + counts[2]
    if mentions != expected:
        raise Unknown(f"{where}: {mentions} mentions of recompiled functions, {expected} of them the alias, the "
                      "definition or a call statement: a form this does not know")
    return new, counts


def _one(job):
    source, target, functions, kept = job
    new, counts = rewrite(read(source), functions, kept, source)
    try:
        same = read(target) == new
    except OSError:
        same = False
    if not same:
        with open(target, "w", encoding="utf-8", newline="") as out:
            out.write(new)
    return counts, not same


def generate(tree, out, root=ROOT, jobs=None, quiet=False):
    """Writes out/ppc_recomp.*.cpp and out/direct_calls.txt; only what changed is written."""
    files = recomp_files(tree)
    functions = set()
    for name in files:
        defined = functions_of(os.path.join(tree, name))
        functions.update(defined)
    identifiers, addresses = named_tokens(root, tree)
    kept = frozenset(name for name in functions if is_named(name, identifiers, addresses))
    functions = frozenset(functions)

    os.makedirs(out, exist_ok=True)
    work = [(os.path.join(tree, name), os.path.join(out, name), functions, kept) for name in files]
    jobs = max(1, min(jobs or 6, len(work), os.cpu_count() or 1))
    if jobs == 1:
        results = [_one(job) for job in work]
    else:
        with concurrent.futures.ProcessPoolExecutor(jobs) as pool:
            results = list(pool.map(_one, work))
    aliases = sum(counts[0] for counts, _ in results)
    direct = sum(counts[1] for counts, _ in results)
    left = sum(counts[2] for counts, _ in results)
    written = sum(1 for _, changed in results if changed)
    if aliases != len(functions):
        raise Unknown(f"{tree}: {aliases} alias lines for {len(functions)} functions: one is defined twice")
    for name in os.listdir(out):
        if re.fullmatch(r"ppc_recomp\.\d+\.cpp", name) and name not in files:
            os.remove(os.path.join(out, name))

    listing = "".join(name + "\n" for name in sorted(kept))
    header = ("# Written by tools/direct_calls.py: the recompiled functions the runtime names. These keep their weak\n"
              "# alias and are called through it; every other call in this folder's copies is direct.\n")
    list_path = os.path.join(out, "direct_calls.txt")
    try:
        same = read(list_path) == header + listing
    except OSError:
        same = False
    if not same:
        with open(list_path, "w", encoding="utf-8", newline="") as target:
            target.write(header + listing)
    if not quiet:
        calls = direct + left
        share = 100.0 * direct / calls if calls else 0.0
        print(f"direct_calls: {tree}: {len(functions)} functions, {len(kept)} kept weak for the runtime; "
              f"{direct} of {calls} calls direct ({share:.1f} %); {written} of {len(files)} files written")
    return {"functions": len(functions), "kept": sorted(kept), "direct": direct, "left": left, "written": written}


def symbols(nm, paths):
    """(type, name) of every symbol the files define."""
    found = []
    for start in range(0, len(paths), 100):  # a command line Windows takes
        done = subprocess.run([nm, "--defined-only"] + paths[start:start + 100], capture_output=True, text=True)
        if done.returncode:
            raise Unknown(f"{nm} failed: {done.stderr.strip()[-400:]}")
        for row in done.stdout.splitlines():
            parts = row.split()
            if len(parts) == 3 and len(parts[1]) == 1:
                found.append((parts[1], parts[2]))
    return found


def check_objects(library, objects, nm):
    """Every recompiled function the runtime's objects define must be a weak symbol of the library."""
    weak, strong = set(), set()
    for kind, name in symbols(nm, [library]):
        (weak if kind in "WwVv" else strong).add(name)
    recompiled = {name[7:] for name in strong if name.startswith("__imp__")} & (weak | strong)
    if not recompiled:
        raise Unknown(f"{library} defines no recompiled function (__imp__X with its X)")
    paths = [os.path.join(directory, name) for directory, _, names in os.walk(objects)
             for name in names if name.endswith((".o", ".obj"))]
    if not paths:
        raise Unknown(f"{objects} has no object files")
    hooks = sorted({name for kind, name in symbols(nm, paths) if kind not in "WwVvUu" and name in recompiled})
    missed = [name for name in hooks if name not in weak]
    return hooks, missed, len(weak & recompiled), len(recompiled)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--tree", help="the recompiled tree (ppc_aw, ppc_aw_mp, ppc_aw_mp_tu17)")
    parser.add_argument("--out", help="the folder the copies with direct calls are written to")
    parser.add_argument("--root", default=ROOT, help="the repository whose runtime/, launcher/ and switch/ are read")
    parser.add_argument("--named", action="store_true", help="print the functions that keep their weak alias")
    parser.add_argument("--jobs", type=int, help="processes (6 at most by default)")
    parser.add_argument("--library", help="with --objects: the recompiled library that was built")
    parser.add_argument("--objects", help="the runtime's build folder, whose objects are checked against --library")
    parser.add_argument("--nm", default="aarch64-none-elf-nm")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    try:
        if args.objects or args.library:
            if not (args.objects and args.library):
                parser.error("--library and --objects go together")
            hooks, missed, weak, recompiled = check_objects(args.library, args.objects, args.nm)
            if missed:
                print(f"direct_calls: {len(missed)} of the runtime's hooks are of functions that {args.library} "
                      "calls directly, so only an indirect call would reach them:", file=sys.stderr)
                for name in missed:
                    print(f"  {name}", file=sys.stderr)
                print("  the library is older than the hook (build it again: switch/build_ppc.sh), or the hook "
                      "is written in a way tools/direct_calls.py does not read", file=sys.stderr)
                return 1
            if not args.quiet:
                print(f"direct_calls: the runtime defines {len(hooks)} recompiled functions, each a weak symbol "
                      f"of {os.path.basename(args.library)} ({weak} weak of {recompiled})")
            return 0
        if not args.tree:
            parser.error("--tree, or --library with --objects")
        if args.named:
            functions = set()
            for name in recomp_files(args.tree):
                functions.update(functions_of(os.path.join(args.tree, name)))
            identifiers, addresses = named_tokens(args.root, args.tree)
            for name in sorted(name for name in functions if is_named(name, identifiers, addresses)):
                print(name)
            return 0
        if not args.out:
            parser.error("--out, or --named")
        generate(args.tree, args.out, args.root, args.jobs, args.quiet)
        return 0
    except Unknown as problem:
        print(f"direct_calls: {problem}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
