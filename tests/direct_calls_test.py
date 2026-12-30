#!/usr/bin/env python3
"""tools/direct_calls.py: the calls it makes direct, and that no hook is one of them.

    python3 tests/direct_calls_test.py

Five things, the first three and the fifth's rewrite on any machine and without a line of the game:
  1. The rewrite, on a made tree: a function nothing names is called by its own name and its alias is a strong
     one, a function the runtime names keeps both, a comment that cites an address names nothing, a second
     run writes nothing, a use the tool does not know stops it, a file gone from the tree goes from the copy.
  2. The repository's hooks are the kind the tool reads. A hook is missed only if its function's address never
     stands in the sources as a token, and these fail when that could be: every address runtime/title.h gives a
     function is a bare eight-digit number the tool's reading keeps; whatever pastes a name onto sub_ takes
     such a number, or by name a macro that is one wherever it is defined (a T_ entry, or a file's own:
     "#define WALK_AT 8227E5A0"), in title.h's own macros or one passing its argument on; nothing defines a
     guest function by another road; every folder switch/CMakeLists.txt compiles is one the tool reads.
  3. That check bites: a made repository with a hook written each wrong way is refused.
  4. With a C++ compiler for ELF (Linux): the copies compile and link, a hooked function is reached by the hook
     from its direct callers' side and through the table, and a hook the tool was not told of DOES NOT LINK
     (the strong alias is a second definition), which --library/--objects reports by name. A library whose
     calls of a hooked function go to the function itself (a compiler that took the weak alias for it) does
     link and misses the hook: --library/--objects reads the calls' relocations and refuses it.
  5. --fp-exact: the negated multiply-adds (vnmsubfp, fnmsub, fnmadd) are written with switch/ppc/guest_fp.h's
     helpers in each form the recompiler has, nothing else moves, a form the tool does not know stops it; and
     (x86-64 Linux with a C++ compiler) the helpers negate every number and leave every NaN as it is.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import direct_calls  # noqa: E402

CHECKS = 0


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


def function(name, body):
    return (f'__attribute__((alias("__imp__{name}"))) PPC_WEAK_FUNC({name});\n'
            f"PPC_FUNC_IMPL(__imp__{name}) {{\n\tPPC_FUNC_PROLOGUE();\n{body}}}\n\n")


# A tree as the recompiler writes one: A calls a helper, B, C and D; B calls an import and C (a tail call).
FILE0 = ('#include "ppc_recomp_shared.h"\n\n'
         + function("sub_82000010", "\t__savegprlr_14(ctx, base);\n"
                                    "\t// bl 0x82000020\n\tctx.lr = 0x82000014;\n\tsub_82000020(ctx, base);\n"
                                    "\t// bl 0x82000030\n\tsub_82000030(ctx, base);\n"
                                    "\tif (ctx.r3.u32 != 0) {\n\t\tsub_82000040(ctx, base);\n\t\treturn;\n\t}\n")
         + function("sub_82000020", "\tctx.r3.u64 = ctx.r3.u64 + 1;\n\t__imp__KeTouch(ctx, base);\n"
                                    "\t// b 0x82000030\n\tsub_82000030(ctx, base);\n\treturn;\n"))
FILE1 = ('#include "ppc_recomp_shared.h"\n\n'
         + function("sub_82000030", "\tctx.r3.u64 = ctx.r3.u64 * 2;\n")
         + function("sub_82000040", "\tctx.r3.u64 = ctx.r3.u64 + 100;\n")
         + function("__savegprlr_14", "\tctx.r4.u64 = ctx.r4.u64 + 1;\n"))
TITLE_H = ("#pragma once\n"
           "// sub_82000020 is cited here, in a comment, and names nothing; so is 0x82000040.\n"
           "#define T_Doubler 82000030   /* the one hook; 82000010 in this comment names nothing either */\n"
           "#define T_DATA_Table 0x83000000u\n"
           "#define MW2_CAT_(a, b) a##b\n#define MW2_CAT(a, b) MW2_CAT_(a, b)\n"
           "#define GUEST_FUNC(name) MW2_CAT(sub_, name)\n#define GUEST_ORIG(name) MW2_CAT(__imp__sub_, name)\n"
           "#define GUEST_ORIGINAL(name) PPC_FUNC_IMPL(GUEST_ORIG(name))\n"
           "#define GUEST_HOOK(name) GUEST_ORIGINAL(name); PPC_FUNC(GUEST_FUNC(name))\n")
HOOK_CPP = ('#include "title.h"\nconst char* kUrl = "http://example.org/";   // 82000040 after a string with //\n'
            "GUEST_HOOK(T_Doubler)\n{\n    GUEST_ORIG(T_Doubler)(ctx, base);\n    ctx.r3.u64 += 1000;\n}\n")


def make_tree(folder):
    tree = os.path.join(folder, "ppc_test")
    write(os.path.join(tree, "ppc_recomp.0.cpp"), FILE0)
    write(os.path.join(tree, "ppc_recomp.1.cpp"), FILE1)
    return tree


def make_root(folder):
    root = os.path.join(folder, "repo")
    write(os.path.join(root, "runtime", "title.h"), TITLE_H)
    write(os.path.join(root, "runtime", "hook.cpp"), HOOK_CPP)
    os.makedirs(os.path.join(root, "launcher"))
    os.makedirs(os.path.join(root, "switch"))
    return root


def the_rewrite(folder):
    tree, root, out = make_tree(folder), make_root(folder), os.path.join(folder, "direct")
    made = direct_calls.generate(tree, out, root, jobs=1, quiet=True)
    check(made["kept"] == ["sub_82000030"], f"only the hooked function is kept weak, not {made['kept']}")
    check(made["functions"] == 5 and made["direct"] == 3 and made["left"] == 2 and made["written"] == 2,
          f"three calls direct and the two of the hooked function left: {made}")
    zero = direct_calls.read(os.path.join(out, "ppc_recomp.0.cpp"))
    one = direct_calls.read(os.path.join(out, "ppc_recomp.1.cpp"))
    check("\t__imp__sub_82000020(ctx, base);\n" in zero, "a call of a function nothing names is direct")
    check("\t\t__imp__sub_82000040(ctx, base);\n\t\treturn;\n" in zero, "and so is a tail call inside a block")
    check("\t__imp____savegprlr_14(ctx, base);\n" in zero, "and a call of a helper the recompiler names")
    check(zero.count("\tsub_82000030(ctx, base);\n") == 2 and "__imp__sub_82000030(ctx" not in zero,
          "both calls of the hooked function go through its weak name")
    check("\t__imp__KeTouch(ctx, base);\n" in zero and "__imp____imp__" not in zero, "an import is left alone")
    check('__attribute__((alias("__imp__sub_82000010"))) PPC_FUNC(sub_82000010);\n' in zero,
          "a function nothing names has a strong alias")
    check('__attribute__((alias("__imp__sub_82000030"))) PPC_WEAK_FUNC(sub_82000030);\n' in one,
          "the hooked function keeps its weak alias")
    check('PPC_FUNC(sub_82000040);' in one and 'PPC_FUNC(__savegprlr_14);' in one, "the others are strong")
    check("// bl 0x82000020\n" in zero and zero.count("\n") == FILE0.count("\n"), "nothing else of the file moves")
    listed = direct_calls.read(os.path.join(out, "direct_calls.txt"))
    check(listed.rstrip().endswith("sub_82000030") and listed.count("\nsub_") == 1, "direct_calls.txt lists it")

    again = direct_calls.generate(tree, out, root, jobs=1, quiet=True)
    check(again["written"] == 0, "a second run writes no file")
    # A copy is not a tree: its strong aliases are not the recompiler's lines, and it is not rewritten twice.
    try:
        direct_calls.rewrite(zero, {"sub_82000010", "sub_82000020", "sub_82000030", "sub_82000040",
                                    "__savegprlr_14"}, {"sub_82000030"})
        check(False, "a copy given to the rewrite as a tree must stop it")
    except direct_calls.Unknown:
        check(True, "a copy given to the rewrite as a tree stops it")

    # A hook added: its function's calls are back through the weak name, and only that file is written.
    write(os.path.join(root, "runtime", "second.cpp"), "void F() { Call(0x82000020u); }\n")
    more = direct_calls.generate(tree, out, root, jobs=2, quiet=True)
    check(more["kept"] == ["sub_82000020", "sub_82000030"] and more["written"] == 1,
          f"an address written 0x...u names its function: {more}")
    check("\tsub_82000020(ctx, base);\n" in direct_calls.read(os.path.join(out, "ppc_recomp.0.cpp")),
          "and its call is left to the weak name")
    write(os.path.join(root, "switch", "CMakeLists.txt"), "add_definitions(-DT_Extra=82000040)\n")
    write(os.path.join(root, "launcher", "names.h"), "extern void __savegprlr_14();\n")
    write(os.path.join(tree, "stubs_generated.cpp"), "void G() { sub_82000010(); }\n")
    all_named = direct_calls.generate(tree, out, root, jobs=1, quiet=True)
    check(len(all_named["kept"]) == 5 and all_named["direct"] == 0,
          "a CMake definition, an identifier and the tree's own stubs name functions too")

    # Forms the tool does not know stop it rather than pass.
    for bad, why in (("\tctx.r3.u64 = (uint64_t)&sub_82000030;\n", "an address taken"),
                     ("\tif (ctx.r3.u32) sub_82000040(ctx, base);\n", "a call that is not a statement of its own"),
                     ("PPC_WEAK_FUNC(sub_82000050) { }\n", "a weak function that is not an alias")):
        write(os.path.join(tree, "ppc_recomp.0.cpp"), FILE0 + bad)
        try:
            direct_calls.generate(tree, out, root, jobs=1, quiet=True)
            check(False, f"{why} must stop the tool")
        except direct_calls.Unknown:
            check(True, why)
    write(os.path.join(tree, "ppc_recomp.0.cpp"), FILE0.replace("\tsub_82000030(ctx, base);\n\treturn;",
                                                                "\t__imp__sub_82000030(ctx, base);\n\treturn;"))
    try:
        direct_calls.generate(tree, out, make_root(os.path.join(folder, "fresh")), jobs=1, quiet=True)
        check(False, "a tree that already calls a hooked function directly must stop the tool")
    except direct_calls.Unknown:
        check(True, "a tree that already calls a hooked function directly stops the tool")
    write(os.path.join(tree, "ppc_recomp.0.cpp"), FILE0)

    os.remove(os.path.join(tree, "ppc_recomp.1.cpp"))
    write(os.path.join(tree, "ppc_recomp.0.cpp"), FILE0.replace("sub_82000030(ctx, base)", "__imp__KeTouch(ctx, base)")
          .replace("sub_82000040(ctx, base)", "__imp__KeTouch(ctx, base)")
          .replace("__savegprlr_14(ctx, base)", "__imp__KeTouch(ctx, base)"))
    direct_calls.generate(tree, out, root, jobs=1, quiet=True)
    check(not os.path.exists(os.path.join(out, "ppc_recomp.1.cpp")), "a file gone from the tree goes from the copies")

    stripped = direct_calls.strip_comments('a = "//x"; // 82000001\nb = \'"\'; /* 82000002\n82000003 */ c = 82000004;\n'
                                           'R"x(// 82000005)x"; d = 1\'000; // 82000006\n')
    kept = set(direct_calls.ADDRESS.findall(stripped))
    check(kept == {"82000004", "82000005"}, f"comments are out and literals in: {sorted(kept)}")


# ---- 2. the repository's hooks are the kind the tool reads -------------------
PASTERS = ("GUEST_HOOK", "GUEST_ORIGINAL", "GUEST_FUNC", "GUEST_ORIG")
DEFINERS = ("PPC_FUNC", "PPC_FUNC_IMPL", "PPC_WEAK_FUNC", "PPC_EXTERN_FUNC")
# title.h's own macros: the only lines that may paste onto sub_ or define a function from a pasted name.
TITLE_MACROS = {
    "#define GUEST_FUNC(name) (*game::Function(GUEST_ADDR(name)))",
    "#define GUEST_ORIG(name) (*MW2_CAT(mw2_original_, name).function)",
    '#define GUEST_ORIGINAL(name) static game::Original MW2_CAT(mw2_original_, name){ "__imp__sub_" MW2_STR(name) }',
    "#define GUEST_HOOK(name) GUEST_ORIGINAL(name); PPC_FUNC_IMPL(MW2_CAT(sub_, name))",
    "#define GUEST_FUNC(name) MW2_CAT(sub_, name)",
    "#define GUEST_ORIG(name) MW2_CAT(__imp__sub_, name)",
    "#define GUEST_ORIGINAL(name) PPC_FUNC_IMPL(GUEST_ORIG(name))",
    "#define GUEST_HOOK(name) GUEST_ORIGINAL(name); PPC_FUNC(GUEST_FUNC(name))",
    '#define GUEST_NAME(name) "sub_" MW2_STR(name)',
}


def logical_lines(text):
    """The file's lines with comments out and continuation lines joined, each with its first line's number."""
    text = direct_calls.strip_comments(text.replace("\r\n", "\n"))     # a Windows checkout's lines
    lines, pending, start = [], "", 0
    for number, line in enumerate(text.split("\n"), 1):
        if not pending:
            start = number
        if line.endswith("\\"):
            pending += line[:-1] + " "
            continue
        lines.append((start, pending + line))
        pending = ""
    return lines


def hook_grammar(root):
    """Every problem with how root's sources name guest functions; none means the tool's reading holds."""
    problems = []
    identifiers, addresses = direct_calls.named_tokens(root)
    sources = [path for path, c_family in direct_calls.scan_files(root, None) if c_family]
    title_h = os.path.join(root, "runtime", "title.h")
    files = {path: logical_lines(direct_calls.read(path)) for path in sources}

    # The addresses title.h gives functions: bare numbers, each one a token the tool keeps.
    entries = {}
    for number, line in files.get(title_h, []):
        match = re.match(r"\s*#\s*define\s+(T_\w+)\s+(.*\S)?\s*$", line)
        if match:
            entries.setdefault(match.group(1), []).append((number, (match.group(2) or "").strip()))
    function_entries = {name for name, values in entries.items()
                        if any(re.fullmatch(r"[0-9A-Fa-f]{8}", value) for _, value in values)}
    for name in sorted(function_entries):
        for number, value in entries[name]:
            if not re.fullmatch(r"[0-9A-Fa-f]{8}", value):
                problems.append(f"{title_h}:{number}: {name} is a function's address elsewhere and '{value}' here")
            elif value.upper() not in addresses:
                problems.append(f"{title_h}:{number}: the tool's reading does not keep {name}'s address {value}")

    # What every macro without parameters is defined as, wherever: a hook takes its function's address by the
    # name of one (title.h's T_ entries; a file's own, as runtime/worker_walk.cpp's WALK_AT, one a title's block).
    macros = {}
    for path, lines in files.items():
        for number, line in lines:
            match = re.match(r"\s*#\s*define\s+(\w+)\s+(.*\S)?\s*$", line)
            if match:
                macros.setdefault(match.group(1), []).append((path, number, (match.group(2) or "").strip()))

    def not_an_address(name):
        """Why pasting this onto sub_ could name a function the tool's reading does not keep; None if it cannot."""
        definitions = macros.get(name)
        if not definitions and re.fullmatch(r"[0-9A-Fa-f]{8}", name):
            definitions = [(None, 0, name)]          # the number itself
        if not definitions:
            return f"{name} is no macro of the sources the tool reads"
        for path, number, value in definitions:
            place = f" at {os.path.relpath(path, root)}:{number}" if path else ""
            if not re.fullmatch(r"[0-9A-Fa-f]{8}", value):
                return f"{name} is '{value}'{place}, not a function's bare eight-digit address"
            if value.upper() not in addresses:
                return f"the tool's reading does not keep {name}'s address {value}{place}"
        return None

    # The macros that pass an argument on to one that pastes it, to a fixed point.
    pasters = {name: 0 for name in PASTERS}          # macro -> which argument is the entry's name
    grown = True
    while grown:
        grown = False
        for path, lines in files.items():
            for number, line in lines:
                define = re.match(r"\s*#\s*define\s+(\w+)\(([^)]*)\)\s*(.*)$", line)
                if not define or define.group(1) in pasters:
                    continue
                parameters = [word.strip() for word in define.group(2).split(",")]
                for macro, position in list(pasters.items()):
                    for use in re.finditer(r"\b%s\s*\(([^()]*)\)" % macro, define.group(3)):
                        arguments = [word.strip() for word in use.group(1).split(",")]
                        if position < len(arguments) and arguments[position] in parameters:
                            pasters[define.group(1)] = parameters.index(arguments[position])
                            grown = True

    for path, lines in files.items():
        for number, line in lines:
            where = f"{os.path.relpath(path, root)}:{number}"
            is_define = re.match(r"\s*#\s*define\s+(\w+)", line)
            normal = " ".join(line.split())
            if is_define and path == title_h and normal in TITLE_MACROS:
                continue
            # Whatever pastes onto sub_ takes a title.h entry by name.
            for macro, position in pasters.items():
                for use in re.finditer(r"\b%s\s*\(([^()]*)\)" % macro, line):
                    if is_define and is_define.group(1) == macro:
                        continue
                    arguments = [word.strip() for word in use.group(1).split(",")]
                    argument = arguments[position] if position < len(arguments) else ""
                    if is_define and is_define.group(1) in pasters:
                        continue          # the macro's own parameter, checked where the macro is used
                    reason = not_an_address(argument)
                    if reason:
                        problems.append(f"{where}: {macro}({argument}): {reason}")
            # A guest function defined any other way: an import (__imp__Name), or a name written out, which the
            # tool keeps as an identifier.
            for definer in DEFINERS:
                for use in re.finditer(r"\b%s\s*\(([^()]*(?:\([^()]*\))?[^()]*)\)" % definer, line):
                    argument = use.group(1).strip()
                    if re.fullmatch(r"__imp__(?!sub_)\w+", argument):
                        continue
                    if re.fullmatch(r"(?:sub_[0-9A-Fa-f]{8}|__(?:save|rest)\w+)", argument):
                        if not direct_calls.is_named(argument, identifiers, addresses):
                            problems.append(f"{where}: the tool's reading does not keep {argument}")
                        continue
                    problems.append(f"{where}: {definer}({argument}) defines a guest function in a way "
                                    "tools/direct_calls.py is not known to read")
            # Pasting onto sub_ outside title.h's macros.
            if re.search(r"\bsub_\s*##|##\s*sub_|MW2_CAT\w*\(\s*(?:__imp__)?sub_", line):
                problems.append(f"{where}: a name is pasted onto sub_ outside runtime/title.h's macros")
    return problems, len(function_entries), sum(len(lines) for lines in files.values())


def compiled_folders(root):
    """The repository folders the Switch programs' build files take sources from."""
    folders = set()
    for build_file in ("switch/CMakeLists.txt", "switch/ppc/CMakeLists.txt"):
        path = os.path.join(root, build_file)
        if not os.path.isfile(path):
            continue
        for line in direct_calls.read(path).split("\n"):
            line = line.split("#", 1)[0]
            for match in re.finditer(r"\$\{(?:ROOT|AW_ROOT)\}/([A-Za-z0-9_.-]+)/[^\s\"]*\.(?:c|cc|cpp|cxx|S|s)\b", line):
                folders.add(match.group(1))
    return folders


def the_repository():
    problems, entries, lines = hook_grammar(ROOT)
    for problem in problems:
        print(f"  {problem}")
    check(not problems, "the runtime names a guest function in a way tools/direct_calls.py does not read: teach "
                        "the tool (and this check) before the direct calls miss a hook")
    check(entries >= 20 and lines > 10000, f"title.h's entries were read ({entries}) and the sources ({lines} lines)")
    # third_party/ and XenonRecomp/ are other projects' code, which names no function of the title.
    folders = compiled_folders(ROOT) - {"third_party", "XenonRecomp"}
    check(folders and folders <= set(direct_calls.SCAN),
          f"the Switch programs compile sources of {sorted(folders)}, the tool reads {direct_calls.SCAN}")
    return entries


def the_check_bites(folder):
    cases = (
        ("runtime/a.cpp", '#include "title.h"\nGUEST_HOOK(T_Doubler)\n{\n}\n', 0),
        ("runtime/a.cpp", '#define ROW_HOOK(name) GUEST_HOOK(name) { }\nROW_HOOK(T_Doubler)\n', 0),
        ("runtime/a.cpp", "PPC_FUNC(__imp__KeTouch) { }\nPPC_FUNC(sub_82000040) { }\n", 0),
        ("runtime/a.cpp", "#define MY_HOOK(a) PPC_FUNC(sub_##a)\nMY_HOOK(82000040) { }\n", 1),
        ("runtime/a.cpp", "#define HALF 8200\nPPC_FUNC(MW2_CAT(sub_, MW2_CAT(HALF, 0040))) { }\n", 1),
        ("runtime/a.cpp", "#define ROW_HOOK(name) GUEST_HOOK(name) { }\nROW_HOOK(Local)\n", 1),
        ("runtime/a.cpp", "GUEST_HOOK(T_DATA_Table) { }\n", 1),
        ("runtime/a.cpp", "GUEST_HOOK(T_Missing) { }\n", 1),
        ("runtime/a.cpp", "PPC_FUNC(MakeName(1)) { }\n", 1),
        ("runtime/title.h", TITLE_H.replace("#define T_Doubler 82000030 ", "#define T_Doubler MW2_CAT(8200, 0030) "), 1),
        ("runtime/title.h", TITLE_H + "#if X\n#undef T_Doubler\n#define T_Doubler (0x82000030)\n#endif\n", 1),
        # A file's own macro for the address (perf-0.4.0-parity's hooks of 5 December 2026 are written so), and
        # the number itself: both stand in the sources as the token the tool reads.
        ("runtime/a.cpp", "#define LOCAL_AT 82000040\nGUEST_HOOK(LOCAL_AT) { }\n", 0),
        ("runtime/a.cpp", "#if X\n#define LOCAL_AT 82000040\n#else\n#define LOCAL_AT 82000020\n#endif\n"
                          "GUEST_HOOK(LOCAL_AT) { }\nvoid f() { GUEST_ORIG(LOCAL_AT)(ctx, base); }\n", 0),
        ("runtime/a.cpp", "GUEST_HOOK(82000040) { }\n", 0),
        ("runtime/a.cpp", "#define LOCAL_AT 0x82000040\nGUEST_HOOK(LOCAL_AT) { }\n", 1),
        ("runtime/a.cpp", "#if X\n#define LOCAL_AT 82000040\n#else\n#define LOCAL_AT MW2_CAT(8200, 0020)\n#endif\n"
                          "GUEST_HOOK(LOCAL_AT) { }\n", 1),
        ("runtime/a.cpp", "#define LOCAL_AT\nGUEST_HOOK(LOCAL_AT) { }\n", 1),
    )
    for index, (name, text, expected) in enumerate(cases):
        root = make_root(os.path.join(folder, f"bite{index}"))
        write(os.path.join(root, name), text)
        problems, _, _ = hook_grammar(root)
        check(bool(problems) == bool(expected),
              f"case {index} ({text.splitlines()[0][:60]}): {'refused' if problems else 'passed'}: {problems[:1]}")
    root = make_root(os.path.join(folder, "folders"))
    write(os.path.join(root, "switch", "CMakeLists.txt"),
          'file(GLOB S "${ROOT}/runtime/*.cpp")\nlist(APPEND S "${ROOT}/newcode/hooks.cpp")\n')
    check(compiled_folders(root) == {"runtime", "newcode"}, "a new source folder in the build file is seen")
    # And the tool's own reading of such a hook: the function of each title's block keeps its weak name.
    root = make_root(os.path.join(folder, "local"))
    write(os.path.join(root, "runtime", "a.cpp"),
          "#if X\n#define LOCAL_AT 82000040\n#else\n#define LOCAL_AT 82000020\n#endif\nGUEST_HOOK(LOCAL_AT) { }\n")
    identifiers, addresses = direct_calls.named_tokens(root)
    named = [name for name in ("sub_82000010", "sub_82000020", "sub_82000030", "sub_82000040")
             if direct_calls.is_named(name, identifiers, addresses)]
    check(named == ["sub_82000020", "sub_82000030", "sub_82000040"],
          f"a hook by a file's own macro keeps its function weak in each title's block: {named}")


# ---- 4. compiled and linked ----------------------------------------------------
CONTEXT_H = """#pragma once
#include <stdint.h>
struct PPCRegister { union { uint64_t u64; uint32_t u32; }; };
struct PPCContext { PPCRegister r3, r4; uint64_t lr; };
#define PPC_FUNC(x) void x(PPCContext& __restrict ctx, uint8_t* base)
#define PPC_FUNC_IMPL(x) extern "C" PPC_FUNC(x)
#define PPC_EXTERN_FUNC(x) extern PPC_FUNC(x)
#define PPC_WEAK_FUNC(x) __attribute__((weak,noinline)) PPC_FUNC(x)
#define PPC_FUNC_PROLOGUE() (void)base
"""
# As the recompiler's: every function declared under both of its names.
SHARED_H = """#pragma once
#include "ppc_context.h"
extern "C" {
PPC_FUNC(__imp__KeTouch);
PPC_FUNC(__imp__sub_82000010); PPC_FUNC(__imp__sub_82000020); PPC_FUNC(__imp__sub_82000030);
PPC_FUNC(__imp__sub_82000040); PPC_FUNC(__imp____savegprlr_14);
PPC_FUNC(sub_82000010); PPC_FUNC(sub_82000020); PPC_FUNC(sub_82000030);
PPC_FUNC(sub_82000040); PPC_FUNC(__savegprlr_14);
}
"""
# The function table is the tree's, as ppc_func_mapping.cpp is: the runtime's sources name no function by it.
MAPPING_CPP = """#include "ppc_recomp_shared.h"
typedef void Function(PPCContext&, uint8_t*);
extern Function* const PPCFuncMappings[] = { sub_82000010, sub_82000020, sub_82000030, sub_82000040 };
"""
MAIN_CPP = """#include <stdio.h>
#include "ppc_recomp_shared.h"
#include "title.h"
extern "C" PPC_FUNC(__imp__KeTouch) { (void)base; ctx.r4.u64 += 10; }
typedef void Function(PPCContext&, uint8_t*);
extern Function* const PPCFuncMappings[];
int main()
{
    PPCContext ctx{};
    ctx.r3.u64 = 0;
    PPCFuncMappings[0](ctx, nullptr);   // A: the helper, B (+1, the import, a tail call of C), C again, D
    printf("%llu %llu", (unsigned long long)ctx.r3.u64, (unsigned long long)ctx.r4.u64);
    ctx.r3.u64 = 5;
    PPCFuncMappings[2](ctx, nullptr);   // C through the table
    printf(" %llu\\n", (unsigned long long)ctx.r3.u64);
    return 0;
}
"""


def compiled(folder):
    compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
    archiver, nm = shutil.which("ar"), shutil.which("nm")
    if not sys.platform.startswith("linux") or not (compiler and archiver and nm):
        print("direct_calls_test: no ELF C++ toolchain here (c++, ar, nm): the link checks were not run")
        return False
    tree, root, out = make_tree(folder), make_root(folder), os.path.join(folder, "direct")
    write(os.path.join(tree, "ppc_context.h"), CONTEXT_H)
    write(os.path.join(tree, "ppc_recomp_shared.h"), SHARED_H)
    write(os.path.join(tree, "ppc_func_mapping.cpp"), MAPPING_CPP)
    write(os.path.join(root, "runtime", "main.cpp"), MAIN_CPP)
    write(os.path.join(root, "runtime", "hook.cpp"), '#include "ppc_recomp_shared.h"\n' + HOOK_CPP)
    build = os.path.join(folder, "build")
    os.makedirs(build)

    def run(*command):
        return subprocess.run(command, capture_output=True, text=True, cwd=build)

    def library(sources, name):
        objects = []
        for index, source in enumerate(sources + [os.path.join(tree, "ppc_func_mapping.cpp")]):
            objects.append(f"{name}{index}.o")
            done = run(compiler, "-std=c++17", "-O2", "-w", "-I", tree, "-c", source, "-o", objects[-1])
            check(done.returncode == 0, f"{os.path.basename(source)} compiles: {done.stderr[-600:]}")
        check(run(archiver, "rcs", f"lib{name}.a", *objects).returncode == 0, "the library is made")
        return os.path.join(build, f"lib{name}.a")

    def program(lib, name, extra=()):
        os.makedirs(os.path.join(build, name), exist_ok=True)
        objects = []
        for source in ("main.cpp", "hook.cpp") + tuple(extra):
            objects.append(os.path.join(name, source + ".o"))
            done = run(compiler, "-std=c++17", "-O2", "-fwrapv", "-I", tree, "-I", os.path.join(root, "runtime"), "-c",
                       os.path.join(root, "runtime", source), "-o", objects[-1])
            check(done.returncode == 0, f"{source} compiles: {done.stderr[-600:]}")
        return run(compiler, *objects, lib, "-o", name + ".exe"), os.path.join(build, name)

    plain = library([os.path.join(tree, f"ppc_recomp.{n}.cpp") for n in (0, 1)], "plain")
    direct_calls.generate(tree, out, root, jobs=1, quiet=True)
    direct = library([os.path.join(out, f"ppc_recomp.{n}.cpp") for n in (0, 1)], "direct")

    # A: r3 = 0 -> B: 1, the import, C by the hook: (1*2)+1000 = 1002 -> C again by the hook: 3004 -> D: 3104; the
    # helper adds 1 to r4, the import 10. Then C through the table with 5: 1010.
    expected = "3104 11 1010"
    outputs = {}
    for name, lib in (("plain", plain), ("direct", direct)):
        linked, _ = program(lib, name)
        check(linked.returncode == 0, f"the {name} program links: {linked.stderr[-600:]}")
        outputs[name] = run(os.path.join(build, name + ".exe")).stdout.strip()
        check(outputs[name] == expected, f"the {name} program's hook is reached by every call: {outputs[name]}")
    hooks, missed, weak, recompiled = direct_calls.check_objects(direct, os.path.join(build, "direct"), nm)
    check(hooks == ["sub_82000030"] and not missed and weak == 1 and recompiled == 5,
          f"--objects: the one hook is of a weak symbol ({hooks}, {missed}, {weak} of {recompiled})")

    # The other road past a hook: the call written to the function itself although its name is weak, as a
    # compiler or a link that took the alias for its function would write it. Nothing of that in what was made;
    # a library made so links, its direct callers miss the hook, and the calls' relocations say it.
    objdump = shutil.which("objdump")
    if objdump:
        for name, lib in (("plain", plain), ("direct", direct)):
            past, calls = direct_calls.calls_past(lib, nm, objdump)
            check(not past and calls > 0, f"no call of the {name} library goes past a weak name: {past}, {calls} read")
        taken = os.path.join(folder, "taken")
        for n in (0, 1):
            text = direct_calls.read(os.path.join(out, f"ppc_recomp.{n}.cpp"))
            write(os.path.join(taken, f"ppc_recomp.{n}.cpp"),
                  text.replace("\tsub_82000030(ctx, base);", "\t__imp__sub_82000030(ctx, base);"))
        library_taken = library([os.path.join(taken, f"ppc_recomp.{n}.cpp") for n in (0, 1)], "taken")
        linked, objects = program(library_taken, "taken")
        output = run(os.path.join(build, "taken.exe")).stdout.strip()
        # A: B (1, the import, C itself: 2), C itself again: 4, D: 104; C through the table is still the hook's.
        check(linked.returncode == 0 and output == "104 11 1010",
              f"calls written past the weak name link, and the hook is not reached from them: {output}")
        past, _ = direct_calls.calls_past(library_taken, nm, objdump)
        check(set(past) == {"sub_82000030"} and past["sub_82000030"] >= 2, f"the relocations show them: {past}")
        tool = subprocess.run([sys.executable, "-B", os.path.join(ROOT, "tools", "direct_calls.py"), "--library",
                               library_taken, "--objects", objects, "--nm", nm], capture_output=True, text=True)
        check(tool.returncode == 1 and "__imp__sub_82000030: " in tool.stderr,
              f"and the tool refuses the library: rc {tool.returncode} {tool.stderr[-200:]}")
    else:
        print("direct_calls_test: no objdump here: the calls' relocations were not read")

    # A hook the library was made without: the plain library takes it, the direct one must not link.
    write(os.path.join(root, "runtime", "late.cpp"),
          '#include "ppc_recomp_shared.h"\nextern "C" PPC_FUNC(sub_82000040) { (void)base; ctx.r3.u64 += 7; }\n')
    linked, _ = program(plain, "plain_late", ("late.cpp",))
    check(linked.returncode == 0 and run(os.path.join(build, "plain_late.exe")).stdout.strip() == "3011 11 1010",
          "the plain library takes a later hook")
    linked, objects = program(direct, "direct_late", ("late.cpp",))
    check(linked.returncode != 0 and "sub_82000040" in linked.stderr,
          f"a hook the direct library was not made for does not link: {linked.stderr[-300:]}")
    hooks, missed, _, _ = direct_calls.check_objects(direct, objects, nm)
    check(missed == ["sub_82000040"], f"and --objects names it: {missed}")
    tool = subprocess.run([sys.executable, "-B", os.path.join(ROOT, "tools", "direct_calls.py"), "--library", direct,
                           "--objects", objects, "--nm", nm], capture_output=True, text=True)
    check(tool.returncode == 1 and "sub_82000040" in tool.stderr, "the tool's own exit says so")
    # The library made again with the hook in the sources takes it.
    direct_calls.generate(tree, out, root, jobs=1, quiet=True)
    again = library([os.path.join(out, f"ppc_recomp.{n}.cpp") for n in (0, 1)], "again")
    linked, _ = program(again, "again_late", ("late.cpp",))
    check(linked.returncode == 0 and run(os.path.join(build, "again_late.exe")).stdout.strip() == "3011 11 1010",
          f"made again, the library takes the hook: {linked.stderr[-300:]}")
    return True


# The negated multiply-adds as the recompiler writes them, a mode line before two of them; and a sign flipped by
# the instruction that does flip a NaN's.
NEGATED_BODY = ("\t// vnmsubfp v29,v9,v8,v6\n"
                "\tsimde_mm_store_ps(ctx.v29.f32, simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(simde_mm_load_ps(ctx.v9.f32), "
                "simde_mm_load_ps(ctx.v8.f32)), simde_mm_load_ps(ctx.v6.f32)), "
                "simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000)))));\n"
                "\t// vnmsubfp128 v58,v18,v19,v58\n\tctx.fpscr.enableFlushMode();\n"
                "\tsimde_mm_store_ps(ctx.v58.f32, simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(simde_mm_load_ps(ctx.v18.f32), "
                "simde_mm_load_ps(ctx.v19.f32)), simde_mm_load_ps(ctx.v58.f32)), "
                "simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000)))));\n"
                "\t// fnmsubs f0,f0,f31,f30\n\tctx.fpscr.disableFlushMode();\n"
                "\tf0.f64 = double(float(-(f0.f64 * f31.f64 - f30.f64)));\n"
                "\t// fnmsub f13,f13,f4,f1\n\tctx.f13.f64 = -(ctx.f13.f64 * ctx.f4.f64 - ctx.f1.f64);\n"
                "\t// fnmadds f1,f9,f31,f13\n\tctx.f1.f64 = double(float(-(ctx.f9.f64 * f31.f64 + ctx.f13.f64)));\n"
                "\t// fneg f11,f11\n\tctx.f11.u64 = ctx.f11.u64 ^ 0x8000000000000000;\n")
HELPERS_CPP = r"""#include <emmintrin.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
// SIMDe's names for what the header uses, on this machine's own.
#define simde__m128 __m128
#define simde__m128i __m128i
#define simde_mm_castps_si128 _mm_castps_si128
#define simde_mm_castsi128_ps _mm_castsi128_ps
#define simde_mm_cmpgt_epi32 _mm_cmpgt_epi32
#define simde_mm_and_si128 _mm_and_si128
#define simde_mm_andnot_si128 _mm_andnot_si128
#define simde_mm_xor_si128 _mm_xor_si128
#define simde_mm_set1_epi32 _mm_set1_epi32
#include "guest_fp.h"
int main()
{
    // 1.5, -0, infinity, the smallest denormal; then four NaNs: quiet and signalling, of both signs.
    static const uint32_t in[] = { 0x3FC00000, 0x80000000, 0x7F800000, 0x00000001, 0x7FC00000, 0xFFC00000, 0x7F800001, 0xFFA55555 };
    static const uint32_t out[] = { 0xBFC00000, 0x00000000, 0xFF800000, 0x80000001, 0x7FC00000, 0xFFC00000, 0x7F800001, 0xFFA55555 };
    int bad = 0;
    for (int i = 0; i < 8; i += 4) {
        uint32_t got[4];
        const __m128 value = _mm_castsi128_ps(_mm_loadu_si128((const __m128i*)(in + i)));
        _mm_storeu_si128((__m128i*)got, _mm_castps_si128(PPC_NEGATE_UNLESS_NAN_PS(value)));
        for (int j = 0; j < 4; j++)
            if (got[j] != out[i + j]) { printf("four: %08X gave %08X, not %08X\n", in[i + j], got[j], out[i + j]); bad++; }
    }
    static const uint64_t din[] = { 0x3FF8000000000000ull, 0x8000000000000000ull, 0xFFF0000000000000ull, 0x0000000000000001ull,
                                    0x7FF8000000000000ull, 0xFFF8000000000000ull, 0x7FF0000000000001ull, 0xFFF5555555555555ull };
    static const uint64_t dout[] = { 0xBFF8000000000000ull, 0x0000000000000000ull, 0x7FF0000000000000ull, 0x8000000000000001ull,
                                     0x7FF8000000000000ull, 0xFFF8000000000000ull, 0x7FF0000000000001ull, 0xFFF5555555555555ull };
    for (int i = 0; i < 8; i++) {
        double value;
        uint64_t got;
        memcpy(&value, din + i, 8);
        value = PPC_NEGATE_UNLESS_NAN(value);
        memcpy(&got, &value, 8);
        if (got != dout[i]) { printf("one: %016llX gave %016llX\n", (unsigned long long)din[i], (unsigned long long)got); bad++; }
    }
    for (int i = 0; i < 8; i++) {
        float value;
        uint32_t got;
        memcpy(&value, in + i, 4);
        value = PPC_NEGATE_UNLESS_NAN(value);
        memcpy(&got, &value, 4);
        if (got != out[i]) { printf("single: %08X gave %08X, not %08X\n", in[i], got, out[i]); bad++; }
    }
    puts(bad ? "FAILED" : "ok");
    return bad != 0;
}
"""


def the_negated(folder):
    text = '#include "ppc_recomp_shared.h"\n\n' + function("sub_82000050", NEGATED_BODY)
    new, count = direct_calls.exact_fp(text)
    check(count == 5, f"the five negated multiply-adds are found, not {count}")
    check("\tsimde_mm_store_ps(ctx.v29.f32, PPC_NEGATE_UNLESS_NAN_PS(simde_mm_sub_ps(simde_mm_mul_ps(simde_mm_load_ps(ctx.v9.f32), "
          "simde_mm_load_ps(ctx.v8.f32)), simde_mm_load_ps(ctx.v6.f32))));\n" in new, "vnmsubfp: the product less the addend, negated unless a NaN")
    check("\tctx.fpscr.enableFlushMode();\n\tsimde_mm_store_ps(ctx.v58.f32, PPC_NEGATE_UNLESS_NAN_PS(simde_mm_sub_ps(" in new,
          "vnmsubfp128, behind its mode line")
    check("\tctx.fpscr.disableFlushMode();\n\tf0.f64 = double(float(PPC_NEGATE_UNLESS_NAN(f0.f64 * f31.f64 - f30.f64)));\n" in new,
          "fnmsubs, a register that is a local")
    check("\tctx.f13.f64 = PPC_NEGATE_UNLESS_NAN(ctx.f13.f64 * ctx.f4.f64 - ctx.f1.f64);\n" in new, "fnmsub")
    check("\tctx.f1.f64 = double(float(PPC_NEGATE_UNLESS_NAN(ctx.f9.f64 * f31.f64 + ctx.f13.f64)));\n" in new, "fnmadds")
    check("\tctx.f11.u64 = ctx.f11.u64 ^ 0x8000000000000000;\n" in new and "simde_mm_xor_ps" not in new and "-(" not in new,
          "fneg, which flips a NaN's sign on the console too, is left; no other flip is")
    check(new.startswith('#include "ppc_recomp_shared.h"\n#include "guest_fp.h"\n') and new.count("\n") == text.count("\n") + 1,
          "the helpers' header is included and nothing else moves")
    same, none = direct_calls.exact_fp(FILE0)
    check(same == FILE0 and none == 0, "a file without one is left as it is")
    for why, bad in (("a negated multiply-add in another form",
                      text.replace("-(ctx.f13.f64 * ctx.f4.f64 - ctx.f1.f64)", "-(ctx.f13.f64 * ctx.f4.f64) + ctx.f1.f64")),
                     ("a statement that is not right behind its comment",
                      text.replace("\t// fnmsub f13,f13,f4,f1\n", "\t// fnmsub f13,f13,f4,f1\n\tctx.r3.u64 = 1;\n")),
                     ("a sign flipped by simde_mm_xor_ps that is not a vnmsubfp's",
                      text.replace("\t// fneg f11,f11\n", "\t// vxor v1,v2,v3\n\tsimde_mm_store_ps(ctx.v1.f32, "
                                   "simde_mm_xor_ps(simde_mm_load_ps(ctx.v2.f32), simde_mm_load_ps(ctx.v3.f32)));\n\t// fneg f11,f11\n"))):
        try:
            direct_calls.exact_fp(bad)
            check(False, f"{why} must stop the tool")
        except direct_calls.Unknown:
            check(True, why)
    # Through the tool's whole run: alone (the calls as generated), and with the direct calls.
    tree, root, out = make_tree(folder), make_root(folder), os.path.join(folder, "generated")
    write(os.path.join(tree, "ppc_recomp.2.cpp"), text)
    alone = direct_calls.generate(tree, out, root, jobs=1, quiet=True, direct=False, fp_exact=True)
    check(alone["direct"] == 0 and alone["negated"] == 5 and alone["kept"] == []
          and direct_calls.read(os.path.join(out, "ppc_recomp.0.cpp")) == FILE0
          and direct_calls.read(os.path.join(out, "ppc_recomp.2.cpp")) == new,
          f"--no-direct --fp-exact: the calls as generated, the five written: {alone}")
    both = direct_calls.generate(tree, out, root, jobs=1, quiet=True, fp_exact=True)
    check(both["direct"] == 3 and both["negated"] == 5 and both["kept"] == ["sub_82000030"],
          f"with direct calls the two are done together: {both}")
    neither = direct_calls.generate(tree, out, root, jobs=1, quiet=True)
    check(neither["negated"] == 0 and "-(ctx.f13.f64 * ctx.f4.f64 - ctx.f1.f64)" in direct_calls.read(os.path.join(out, "ppc_recomp.2.cpp")),
          "and without --fp-exact they are left as generated")


# A vector loaded and stored as the recompiler writes them, a splat that turns nothing round whole, and a load of
# part of a vector, which looks up another of VectorMaskL's tables.
REVERSED_BODY = ("\t// lvx128 v63,r0,r11\n\tsimde_mm_store_si128((simde__m128i*)ctx.v63.u8, "
                 "simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)(base + ((ctx.r11.u32) & ~0xF))), "
                 "simde_mm_load_si128((simde__m128i*)VectorMaskL)));\n"
                 "\t// lvlx v1,0,r3\n\ttemp.u32 = ctx.r3.u32;\n\tsimde_mm_store_si128((simde__m128i*)ctx.v1.u8, "
                 "simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)(base + (temp.u32 & ~0xF))), "
                 "simde_mm_load_si128((simde__m128i*)&VectorMaskL[(temp.u32 & 0xF) * 16])));\n")


def the_reversed(folder):
    text = '#include "ppc_recomp_shared.h"\n\n' + function("sub_82000060", REVERSED_BODY)
    new, count, normals = direct_calls.vectors(text)
    check(count == 1 and normals == 0 and "\tsimde_mm_store_si128((simde__m128i*)ctx.v63.u8, PPC_REVERSED(simde_mm_load_si128("
          "(simde__m128i*)(base + ((ctx.r11.u32) & ~0xF)))));\n" in new, f"lvx: the load turned round by PPC_REVERSED: {new}")
    check(new[new.index("\t// lvlx"):] == text[text.index("\t// lvlx"):], "lvlx, whose table depends on the address, is left")
    check(new.startswith('#include "ppc_recomp_shared.h"\n#include "guest_vector.h"\n'), "the header is included")
    check(direct_calls.vectors(FILE0) == (FILE0, 0, 0), "a file without one is left as it is")
    try:
        direct_calls.vectors(text.replace("simde_mm_shuffle_epi8(", "simde_mm_other(", 1))
        check(False, "the table used in another way must stop the tool")
    except direct_calls.Unknown:
        check(True, "the table used in another way stops the tool")
    tree, root, out = make_tree(folder), make_root(folder), os.path.join(folder, "generated")
    write(os.path.join(tree, "ppc_recomp.2.cpp"), text)
    done = direct_calls.generate(tree, out, root, jobs=1, quiet=True, vectors_=True)
    check(done["turned"] == 1 and direct_calls.read(os.path.join(out, "ppc_recomp.2.cpp")).count("PPC_REVERSED(") == 1,
          f"through the tool's whole run: {done}")


# A normal taken apart and put together, as the recompiler writes the two.
UNPACK_LINES = """\ttemp.u32 = ctx.v62.u32[0];
\tvTemp.u32[3] = 0x40400000 + uint32_t(int32_t(temp.u32 << 22) >> 22);
\tvTemp.u32[2] = 0x40400000 + uint32_t(int32_t(temp.u32 << 12) >> 22);
\tvTemp.u32[1] = 0x40400000 + uint32_t(int32_t(temp.u32 << 2) >> 22);
\tvTemp.u32[0] = 0x40400000 + (temp.u32 >> 30);
\tctx.v6 = vTemp;
"""
PACK_LINES = """\tvTemp.s32[0] = int32_t(ctx.v8.u32[3]) - 0x40400000;
\tvTemp.s32[0] = vTemp.s32[0] < -512 ? -512 : (vTemp.s32[0] > 511 ? 511 : vTemp.s32[0]);
\ttemp.u32 = (uint32_t(vTemp.s32[0]) & 0x3FF) << 20;
\tvTemp.s32[1] = int32_t(ctx.v8.u32[2]) - 0x40400000;
\tvTemp.s32[1] = vTemp.s32[1] < -512 ? -512 : (vTemp.s32[1] > 511 ? 511 : vTemp.s32[1]);
\ttemp.u32 |= (uint32_t(vTemp.s32[1]) & 0x3FF) << 10;
\tvTemp.s32[2] = int32_t(ctx.v8.u32[1]) - 0x40400000;
\tvTemp.s32[2] = vTemp.s32[2] < -512 ? -512 : (vTemp.s32[2] > 511 ? 511 : vTemp.s32[2]);
\ttemp.u32 |= (uint32_t(vTemp.s32[2]) & 0x3FF) << 0;
\tvTemp.s32[3] = int32_t(ctx.v8.u32[0]) - 0x40400000;
\tvTemp.s32[3] = vTemp.s32[3] < -2 ? -2 : (vTemp.s32[3] > 1 ? 1 : vTemp.s32[3]);
\ttemp.u32 |= (uint32_t(vTemp.s32[3]) & 0x3) << 30;
\tctx.v63.u32[3] = temp.u32;
"""


def the_normals():
    def file(body):
        return '#include "ppc_recomp_shared.h"\n\n' + function("sub_82000060", body)
    new, turned, normals = direct_calls.vectors(file(UNPACK_LINES + PACK_LINES))
    check((turned, normals) == (0, 2), f"both found: {turned} {normals}")
    check("\ttemp.u32 = ctx.v62.u32[0];\n"
          "\tsimde_mm_store_si128((simde__m128i*)vTemp.u32, PPC_NORMAL_UNPACKED(temp.u32));\n\tctx.v6 = vTemp;\n"
          "\ttemp.u32 = PPC_NORMAL_PACKED(simde_mm_load_si128((simde__m128i*)ctx.v8.u32));\n"
          "\tctx.v63.u32[3] = temp.u32;\n" in new, f"each in one statement, what is round them left: {new}")
    # One component from another register, another limit, a component left out: not this instruction.
    for old, other in (("int32_t(ctx.v8.u32[1])", "int32_t(ctx.v9.u32[1])"), ("< -2 ? -2", "< -1 ? -1"),
                       ("\tvTemp.u32[1] = 0x40400000 + uint32_t(int32_t(temp.u32 << 2) >> 22);\n", "")):
        try:
            direct_calls.vectors(file((UNPACK_LINES + PACK_LINES).replace(old, other)))
            check(False, f"must stop the tool: {other or 'a line less'}")
        except direct_calls.Unknown:
            check(True, "a normal in another form stops the tool")


VECTORS_CPP = r"""#include <emmintrin.h>
#include <stdint.h>
#include <stdio.h>
typedef __m128i simde__m128i;
#include "guest_vector.h"
int main()
{
    uint8_t in[16], out[16];
    for (int i = 0; i < 16; i++) in[i] = uint8_t(i * 17 + 3);
    _mm_storeu_si128((__m128i*)out, PPC_REVERSED(_mm_loadu_si128((const __m128i*)in)));
    for (int i = 0; i < 16; i++) if (out[i] != in[15 - i]) { printf("byte %d\n", i); return 1; }
    // The two as the recompiler writes them, against the header's: every number a component can be from well below its
    // least to well above its most, in each place, and words of every kind.
    struct Vector { alignas(16) union { uint32_t u32[4]; int32_t s32[4]; }; };
    struct Word { uint32_t u32; };
    struct { Vector v6, v8, v62, v63; } ctx;
    uint32_t seed = 12345;
    for (int i = 0; i < 400000; i++) {
        Vector vTemp;
        Word temp;
        for (int n = 0; n < 4; n++) {
            seed = seed * 1664525 + 1013904223;
            ctx.v62.u32[n] = seed ^ (seed >> 15);
            ctx.v8.u32[n] = i & 1 ? 0x40400000 + uint32_t(int32_t(seed >> 12) % 1400 - 700) : ctx.v62.u32[n];
            if (i % 8 == 3) ctx.v8.u32[n] = 0x40400000 + uint32_t(int32_t(seed >> 12) % 9 - 4);
            if (i % 8 == 5) ctx.v8.u32[n] = 0xC0400000 + uint32_t(int32_t(seed >> 12) % 9 - 4); // where the difference wraps
        }
UNPACK_LINES
PACK_LINES
        Vector apart;
        _mm_store_si128((__m128i*)apart.u32, PPC_NORMAL_UNPACKED(ctx.v62.u32[0]));
        for (int n = 0; n < 4; n++) if (apart.u32[n] != ctx.v6.u32[n]) { printf("taken apart: %08x\n", ctx.v62.u32[0]); return 1; }
        if (PPC_NORMAL_PACKED(_mm_load_si128((const __m128i*)ctx.v8.u32)) != ctx.v63.u32[3]) { printf("packed: %d\n", i); return 1; }
    }
    printf("ok\n");
}
""".replace("UNPACK_LINES", UNPACK_LINES).replace("PACK_LINES", PACK_LINES)


def the_vector_helpers(folder):
    # Clang's: the Switch's compiler of this code, and the one that has __builtin_shufflevector in every version.
    compiler = shutil.which("clang++") or shutil.which("clang++-18")
    if not sys.platform.startswith("linux") or not compiler or os.uname().machine != "x86_64":
        return False
    source, program = os.path.join(folder, "vectors.cpp"), os.path.join(folder, "vectors")
    write(source, VECTORS_CPP)
    done = subprocess.run([compiler, "-std=c++17", "-O2", "-fwrapv", "-I", os.path.join(ROOT, "switch", "ppc"), source, "-o", program],
                          capture_output=True, text=True)
    check(done.returncode == 0, f"switch/ppc/guest_vector.h compiles: {done.stderr[-600:]}")
    ran = subprocess.run([program], capture_output=True, text=True)
    check(ran.returncode == 0 and ran.stdout.strip() == "ok", f"guest_vector.h does what the recompiler's own lines do: {ran.stdout}")
    return True


def the_helpers(folder):
    compiler = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
    if not sys.platform.startswith("linux") or not compiler or os.uname().machine != "x86_64":
        return False
    source, program = os.path.join(folder, "helpers.cpp"), os.path.join(folder, "helpers")
    write(source, HELPERS_CPP)
    for level in ("-O0", "-O2"):
        done = subprocess.run([compiler, "-std=c++17", level, "-I", os.path.join(ROOT, "switch", "ppc"), source, "-o", program],
                              capture_output=True, text=True)
        check(done.returncode == 0, f"switch/ppc/guest_fp.h compiles ({level}): {done.stderr[-600:]}")
        ran = subprocess.run([program], capture_output=True, text=True)
        check(ran.returncode == 0 and ran.stdout.strip() == "ok",
              f"the helpers negate every number and leave every NaN as it is ({level}): {ran.stdout[-400:]}")
    return True


def main():
    folder = tempfile.mkdtemp(prefix="direct_calls_test_")
    try:
        the_rewrite(os.path.join(folder, "rewrite"))
        the_negated(os.path.join(folder, "negated"))
        the_reversed(os.path.join(folder, "reversed"))
        the_normals()
        entries = the_repository()
        the_check_bites(os.path.join(folder, "bites"))
        linked = compiled(os.path.join(folder, "compiled"))
        helpers = the_helpers(os.path.join(folder, "helpers"))
        vectors = the_vector_helpers(os.path.join(folder, "vectors"))
    finally:
        shutil.rmtree(folder, ignore_errors=True)
    print(f"direct_calls_test: {CHECKS} checks passed; {entries} function entries of runtime/title.h read"
          + ("" if linked else "; the link checks were not run")
          + ("" if helpers else "; guest_fp.h's helpers were not run (x86-64 Linux with a C++ compiler runs them)")
          + ("" if vectors else "; guest_vector.h's were not run (x86-64 Linux with clang runs them)"))


if __name__ == "__main__":
    main()
