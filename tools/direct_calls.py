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

With --fp-exact the copies also have the PowerPC's negated multiply-adds (vnmsubfp, fnmsub, fnmadd) as the console
computes them: the recompiler writes the multiply-add with its sign flipped whatever it is, and the console does
not negate a NaN (switch/ppc/guest_fp.h has the two helpers and what was seen without them). --no-direct leaves
the calls and the aliases as generated, for a build that asks for that alone.

With --locals they also have the argument registers no other function reads in locals (tools/local_registers.py).
With --vectors the byte order of a whole vector is turned round by an operation the compiler knows instead of a
lookup in a table it must take for a variable, and a normal packed in a word is taken apart and put together four
components at a time (switch/ppc/guest_vector.h).
With --singles an operation of single precision whose operands are known to be singles is one of the processor's
(tools/single_floats.py).

Which functions the runtime names: every recompiled function whose name is an identifier in the runtime's
sources, or whose address (sub_82450EF8: 82450EF8) stands there as a hexadecimal number, with or without 0x, in
any case. That is how the runtime writes them (runtime/title.h: "#define T_Com_Error 82450EF8", or a file's own
"#define WALK_AT 8227E5A0" in runtime/worker_walk.cpp, pasted onto sub_ by GUEST_HOOK, GUEST_FUNC and GUEST_ORIG),
and it takes in the hooks built from pieces (a macro that passes its argument on to GUEST_HOOK) and the ones
behind a build option or another title's block without reading the
preprocessor's mind. It names too many (a function the runtime only calls, an address another title's block
happens to share, a constant): those lose their inlining and nothing else. Comments do not count, since they
cite addresses freely. The sources read are runtime/, launcher/ and switch/ (C, C++ and assembly with their
headers, and the CMake files, which can define a name on a command line) and the tree's own files beside the
generated code (stubs_generated.cpp).

What keeps a hook from being missed:
  - the strong alias. A hook of a function this did not keep weak is a second definition of sub_X, and the
    program does not link: a library made before a hook was added cannot be linked with the runtime that has it.
  - --library LIB --objects DIR: every recompiled function the runtime's objects define must be a weak symbol of
    the library, and no call in the library may go to __imp__X where X is weak (a compiler or a link that took a
    weak alias for its function: the program would link and the hook not be reached). switch/build.sh runs it
    on every build that has direct calls, for a plainer message than the linker's.
  - tests/direct_calls_test.py: every way the runtime's sources define a guest function is one this reads.

    tools/direct_calls.py --tree ppc_aw_mp_tu17 --out out/switch-ppc-awmp17-direct/generated --fp-exact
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

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import local_registers  # noqa: E402
import single_floats  # noqa: E402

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


# The negated multiply-adds (switch/ppc/guest_fp.h): the recompiler's comment that names the instruction, a line
# that sets the floating point's mode where it writes one, and the statement, in the two forms it has.
NEGATED = re.compile(r"^(?P<comment>[ \t]*// (?P<what>vnmsubfp(?:128)?|fnmsubs?|fnmadds?)\.? [^\n]*\n)"
                     r"(?P<mode>[ \t]*ctx\.fpscr\.\w+\(\);\n)?(?P<statement>[^\n]*)$", re.M)
NEGATED_COMMENT = re.compile(r"^[ \t]*// (?:vnmsubfp(?:128)?|fnmsubs?|fnmadds?)\.? ", re.M)
SIGN_FLIP = ", simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))))"
VECTOR = re.compile(r"^(?P<store>[ \t]*simde_mm_store_ps\([\w.]+, )simde_mm_xor_ps\("
                    r"(?P<sum>simde_mm_sub_ps\(simde_mm_mul_ps\(.+\), .+\))" + re.escape(SIGN_FLIP) + r"\);$")
SCALAR = re.compile(r"^(?P<set>[ \t]*[\w.]+\.f64 = )(?P<single>double\(float\()?"
                    r"-\((?P<sum>[\w.]+\.f64 \* [\w.]+\.f64 [-+] [\w.]+\.f64)\)(?(single)\)\));$")
INCLUDE = '#include "ppc_recomp_shared.h"\n'
# A vector's bytes turned round (lvx, stvx and what is made of them): the first of VectorMaskL's lookups.
LOOKUP = "simde_mm_shuffle_epi8("
REVERSING = ", simde_mm_load_si128((simde__m128i*)VectorMaskL))"
# vupkd3d128 and vpkd3d128 of a normal in a word (10:10:10:2), a component at a time.
UNPACKED = re.compile(r"""\tvTemp\.u32\[3\] = 0x40400000 \+ uint32_t\(int32_t\(temp\.u32 << 22\) >> 22\);
\tvTemp\.u32\[2\] = 0x40400000 \+ uint32_t\(int32_t\(temp\.u32 << 12\) >> 22\);
\tvTemp\.u32\[1\] = 0x40400000 \+ uint32_t\(int32_t\(temp\.u32 << 2\) >> 22\);
\tvTemp\.u32\[0\] = 0x40400000 \+ \(temp\.u32 >> 30\);
""")
PACKED = re.compile("".join(
    rf"\tvTemp\.s32\[{n}\] = int32_t\({register}\.u32\[{3 - n}\]\) - 0x40400000;\n"
    rf"\tvTemp\.s32\[{n}\] = vTemp\.s32\[{n}\] < {least} \? {least} : \(vTemp\.s32\[{n}\] > {most} \? {most} : vTemp\.s32\[{n}\]\);\n"
    rf"\ttemp\.u32 {set_} \(uint32_t\(vTemp\.s32\[{n}\]\) & {mask}\) << {up};\n"
    for n, register, least, most, set_, mask, up in (
        (0, r"(?P<register>[\w.]+)", -512, 511, "=", "0x3FF", 20), (1, "(?P=register)", -512, 511, r"\|=", "0x3FF", 10),
        (2, "(?P=register)", -512, 511, r"\|=", "0x3FF", 0), (3, "(?P=register)", -2, 1, r"\|=", "0x3", 30))))


def exact_fp(text, where="the tree"):
    """One generated file with its negated multiply-adds as the console computes them, and how many it has."""
    count = [0]

    def statement(match):
        vector = match.group("what").startswith("v")
        found = (VECTOR if vector else SCALAR).match(match.group("statement"))
        if not found:
            raise Unknown(f"{where}: {match.group('comment').strip()[3:]} is written in a form this does not know: "
                          f"{match.group('statement').strip()[:200]}")
        count[0] += 1
        if vector:
            new = f"{found.group('store')}PPC_NEGATE_UNLESS_NAN_PS({found.group('sum')}));"
        else:
            single = found.group("single")
            new = f"{found.group('set')}{single or ''}PPC_NEGATE_UNLESS_NAN({found.group('sum')}){'))' if single else ''};"
        return match.group("comment") + (match.group("mode") or "") + new

    new = NEGATED.sub(statement, text)
    if count[0] != len(NEGATED_COMMENT.findall(text)):
        raise Unknown(f"{where}: {len(NEGATED_COMMENT.findall(text))} negated multiply-adds, {count[0]} of them with "
                      "their statement where this looks for it")
    if "simde_mm_xor_ps(" in new:
        raise Unknown(f"{where}: a sign flipped by simde_mm_xor_ps that is not a vnmsubfp's: a form this does not know")
    if count[0]:
        new = including(new, "guest_fp.h", where)
    return new, count[0]


def including(text, header, where):
    if not text.startswith(INCLUDE):
        raise Unknown(f"{where} does not begin with {INCLUDE.strip()}")
    return f'{INCLUDE}#include "{header}"\n{text[len(INCLUDE):]}'


def vectors(text, where="the tree"):
    """One generated file with a vector's bytes turned round by an operation the compiler knows and its packed
    normals taken apart and put together at once (switch/ppc/guest_vector.h), and how many there are of each."""
    parts, begin, count = [], 0, 0
    while (end := text.find(REVERSING, begin)) >= 0:
        # Back from the call's last argument to the parenthesis that opened the call.
        depth, n = 1, end
        while depth:
            n -= 1
            depth += {")": 1, "(": -1}.get(text[n], 0)
            if text[n] == "\n":
                raise Unknown(f"{where}: {REVERSING} without its call before it")
        first = n - len(LOOKUP) + 1
        if text[first:n + 1] != LOOKUP or first < begin:
            raise Unknown(f"{where}: VectorMaskL used in a form this does not know: {text[first:end][:200]}")
        parts += [text[begin:first], "PPC_REVERSED(", text[n + 1:end], ")"]
        begin = end + len(REVERSING)
        count += 1
    new, unpacked = UNPACKED.subn(
        "\tsimde_mm_store_si128((simde__m128i*)vTemp.u32, PPC_NORMAL_UNPACKED(temp.u32));\n", "".join(parts) + text[begin:])
    new, packed = PACKED.subn(
        lambda m: f"\ttemp.u32 = PPC_NORMAL_PACKED(simde_mm_load_si128((simde__m128i*){m.group('register')}.u32));\n", new)
    if new.count("- 0x40400000;") or new.count("0x40400000 + (temp.u32 >> 30)"):
        raise Unknown(f"{where}: a normal packed or taken apart in a form this does not know")
    if not count + unpacked + packed:
        return text, 0, 0
    return including(new, "guest_vector.h", where), count, unpacked + packed


def rewrite(text, functions, kept, where="the tree", fp_exact=False, vectors_=False):
    """One generated file with its direct calls and, asked, its negated multiply-adds as the console computes
    them and its vectors handled whole (vectors). Returns the text and (aliases, direct calls, calls left,
    negated multiply-adds written, vectors turned round, packed normals)."""
    counts = [0, 0, 0, 0, 0, 0]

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
    if fp_exact:
        new, counts[3] = exact_fp(new, where)
    if vectors_:
        new, *counts[4:] = vectors(new, where)
    return new, counts


# The title as tools/local_registers.py read it, and its functions by file; in each process of generate()'s pool.
_LOCALS = None


def _start(locals_):
    global _LOCALS
    _LOCALS = locals_


def _one(job):
    source, target, functions, kept, fp_exact, vectors_, singles_ = job
    text, moved, narrowed = read(source), (0, 0), (0, 0)
    if _LOCALS:
        title, files = _LOCALS
        text, *moved = local_registers.rewrite(text, title, files[source])
    new, counts = rewrite(text, functions, kept, source, fp_exact, vectors_)
    if singles_:
        new, *narrowed = single_floats.rewrite(new)
    try:
        same = read(target) == new
    except OSError:
        same = False
    if not same:
        with open(target, "w", encoding="utf-8", newline="") as out:
            out.write(new)
    return counts + list(moved) + list(narrowed), not same


def generate(tree, out, root=ROOT, jobs=None, quiet=False, direct=True, fp_exact=False, locals_=False,
             vectors_=False, singles_=False):
    """Writes out/ppc_recomp.*.cpp and out/direct_calls.txt; only what changed is written."""
    if locals_ and not direct:
        raise Unknown("--locals needs direct calls: a call that may reach any function may read any register")
    files = recomp_files(tree)
    functions = set()
    for name in files:
        defined = functions_of(os.path.join(tree, name))
        functions.update(defined)
    if direct:
        identifiers, addresses = named_tokens(root, tree)
        kept = frozenset(name for name in functions if is_named(name, identifiers, addresses))
    else:
        kept = frozenset(functions)
    functions = frozenset(functions)

    os.makedirs(out, exist_ok=True)
    work = [(os.path.join(tree, name), os.path.join(out, name), functions, kept, fp_exact, vectors_,
             singles_) for name in files]
    jobs = max(1, min(jobs or 6, len(work), os.cpu_count() or 1))
    title = None
    if locals_:
        try:
            title = local_registers.read_title([job[0] for job in work], kept, jobs)
        except local_registers.Unknown as problem:
            raise Unknown(f"{tree}: {problem}")
    if jobs == 1:
        _start(title)
        results = [_one(job) for job in work]
    else:
        with concurrent.futures.ProcessPoolExecutor(jobs, initializer=_start, initargs=(title,)) as pool:
            results = list(pool.map(_one, work))
    aliases = sum(counts[0] for counts, _ in results)
    made_direct = sum(counts[1] for counts, _ in results)
    left = sum(counts[2] for counts, _ in results)
    negated = sum(counts[3] for counts, _ in results)
    turned, normals, moved, mentioned, narrowed, singles = (sum(counts[n] for counts, _ in results)
                                                             for n in range(4, 10))
    written = sum(1 for _, changed in results if changed)
    if aliases != len(functions):
        raise Unknown(f"{tree}: {aliases} alias lines for {len(functions)} functions: one is defined twice")
    for name in os.listdir(out):
        if re.fullmatch(r"ppc_recomp\.\d+\.cpp", name) and name not in files:
            os.remove(os.path.join(out, name))

    if direct:
        listing = "".join(name + "\n" for name in sorted(kept))
        header = ("# Written by tools/direct_calls.py: the recompiled functions the runtime names. These keep their weak\n"
                  "# alias and are called through it; every other call in this folder's copies is direct.\n")
    else:
        listing = ""
        header = ("# Written by tools/direct_calls.py --no-direct: every call in this folder's copies goes through the\n"
                  "# function's weak alias, as generated.\n")
    list_path = os.path.join(out, "direct_calls.txt")
    try:
        same = read(list_path) == header + listing
    except OSError:
        same = False
    if not same:
        with open(list_path, "w", encoding="utf-8", newline="") as target:
            target.write(header + listing)
    if not quiet:
        calls = made_direct + left
        share = 100.0 * made_direct / calls if calls else 0.0
        print(f"direct_calls: {tree}: {len(functions)} functions, "
              + (f"{len(kept)} kept weak for the runtime; {made_direct} of {calls} calls direct ({share:.1f} %); "
                 if direct else "the calls as generated; ")
              + (f"{negated} negated multiply-adds as the console computes them; " if fp_exact else "")
              + (f"{turned} vectors turned round by an operation the compiler knows, {normals} packed normals handled at once; " if vectors_ else "")
              + (f"{moved} of {mentioned} uses of an argument register are of a local; " if locals_ else "")
              + (f"{narrowed} of {singles} operations of single precision are ones; " if singles_ else "")
              + f"{written} of {len(files)} files written")
    return {"functions": len(functions), "kept": sorted(kept) if direct else [], "direct": made_direct, "left": left,
            "written": written, "negated": negated, "turned": turned, "normals": normals, "moved": moved, "mentioned": mentioned,
            "narrowed": narrowed, "singles": singles}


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


def library_names(library, nm):
    """The library's weak symbols, and its recompiled functions (X where it defines __imp__X too)."""
    weak, strong = set(), set()
    for kind, name in symbols(nm, [library]):
        (weak if kind in "WwVv" else strong).add(name)
    recompiled = {name[7:] for name in strong if name.startswith("__imp__")} & (weak | strong)
    if not recompiled:
        raise Unknown(f"{library} defines no recompiled function (__imp__X with its X)")
    return weak, recompiled


def check_objects(library, objects, nm):
    """Every recompiled function the runtime's objects define must be a weak symbol of the library."""
    weak, recompiled = library_names(library, nm)
    paths = [os.path.join(directory, name) for directory, _, names in os.walk(objects)
             for name in names if name.endswith((".o", ".obj"))]
    if not paths:
        raise Unknown(f"{objects} has no object files")
    hooks = sorted({name for kind, name in symbols(nm, paths) if kind not in "WwVvUu" and name in recompiled})
    missed = [name for name in hooks if name not in weak]
    return hooks, missed, len(weak & recompiled), len(recompiled)


# A relocation as objdump -r prints it: where, its kind, the symbol and what is added to it.
RELOCATION = re.compile(r"^[0-9A-Fa-f]+\s+(R_\w+)\s+(\S+?)(?:[+-]0x[0-9A-Fa-f]+)?\s*$")


def calls_past(library, nm, objdump):
    """The library's calls of __imp__X where X is one of its weak names, counted by X, and the calls read.

    A function the runtime may replace is called by its weak name, and a compiler or a link that took the weak
    alias for its function would write the call to __imp__X instead: the program links, and a hook of X is not
    reached from there. Nothing else says so."""
    weak, recompiled = library_names(library, nm)
    replaceable = weak & recompiled
    try:
        listing = subprocess.Popen([objdump, "-r", library], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                   text=True, errors="replace")
    except OSError as problem:
        raise Unknown(f"{objdump} did not start ({problem}): name the library's objdump with --objdump")
    past, calls = {}, 0
    for row in listing.stdout:
        # Most of a library's relocations are of data (a counting build has ten million): the kind first.
        if "CALL" not in row and "JUMP" not in row and "PLT" not in row:
            continue
        match = RELOCATION.match(row)
        if not match or not re.search(r"CALL|JUMP|PLT", match.group(1)):
            continue
        calls += 1
        target = match.group(2)
        if target.startswith("__imp__") and target[7:] in replaceable:
            past[target[7:]] = past.get(target[7:], 0) + 1
    if listing.wait():
        raise Unknown(f"{objdump} -r {library} failed")
    if not calls:
        raise Unknown(f"{objdump} -r {library} shows no call: its relocations are not read")
    return past, calls


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--tree", help="the recompiled tree (ppc_aw, ppc_aw_mp, ppc_aw_mp_tu17)")
    parser.add_argument("--out", help="the folder the copies are written to")
    parser.add_argument("--root", default=ROOT, help="the repository whose runtime/, launcher/ and switch/ are read")
    parser.add_argument("--named", action="store_true", help="print the functions that keep their weak alias")
    parser.add_argument("--jobs", type=int, help="processes (6 at most by default)")
    parser.add_argument("--library", help="with --objects: the recompiled library that was built")
    parser.add_argument("--objects", help="the runtime's build folder, whose objects are checked against --library")
    parser.add_argument("--nm", default="aarch64-none-elf-nm")
    parser.add_argument("--objdump", help="the same tools' objdump (default: --nm's name with objdump for nm)")
    parser.add_argument("--quiet", action="store_true")
    parser.add_argument("--no-direct", action="store_true", help="leave the calls and the aliases as generated")
    parser.add_argument("--fp-exact", action="store_true",
                        help="write the negated multiply-adds as the console computes them (switch/ppc/guest_fp.h)")
    parser.add_argument("--locals", action="store_true",
                        help="keep in locals the argument registers no other function reads (tools/local_registers.py)")
    parser.add_argument("--vectors", action="store_true",
                        help="turn a vector's bytes round and handle its packed normals whole (switch/ppc/guest_vector.h)")
    parser.add_argument("--singles", action="store_true",
                        help="work out in single precision what is known to be one (tools/single_floats.py)")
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
            objdump = args.objdump or re.sub(r"nm(\.exe)?$", r"objdump\1", args.nm)
            past, calls = calls_past(args.library, args.nm, objdump)
            if past:
                print(f"direct_calls: {sum(past.values())} calls in {args.library} go to a function itself where "
                      "its weak name is to be called, so a hook of it is not reached from them:", file=sys.stderr)
                for name, count in sorted(past.items()):
                    print(f"  __imp__{name}: {count}", file=sys.stderr)
                print("  the compiler or the link took a weak alias for its function: this library is not to be "
                      "linked into a program", file=sys.stderr)
                return 1
            if not args.quiet:
                print(f"direct_calls: the runtime defines {len(hooks)} recompiled functions, each a weak symbol "
                      f"of {os.path.basename(args.library)} ({weak} weak of {recompiled}), and none of its "
                      f"{calls} calls goes past a weak name")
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
        generate(args.tree, args.out, args.root, args.jobs, args.quiet, not args.no_direct, args.fp_exact, args.locals,
                 args.vectors, args.singles)
        return 0
    except Unknown as problem:
        print(f"direct_calls: {problem}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
