#!/usr/bin/env python3
"""What switch/mark_stores.sh makes of recompiled code, on the checks' own tree.

tests/guest_form/raw is code in the form the recompiler writes it (hand-written: none of it is a game's);
tests/guest_form/tree is what the script leaves of it, which tests/guest_form_test.cpp compiles in every
form of runtime/mmio_hook.h and runs. This check runs the script on a copy of raw and wants tree, line for
line; then runs it again and wants nothing changed; then asks for the lines the rules are about.

    python3 -B tests/guest_form_passes_test.py            # check
    python3 -B tests/guest_form_passes_test.py --update   # write tests/guest_form/tree again

The script is bash with GNU sed and grep. A Windows checkout has CRLF line ends, which bash does not
take: the copies this runs and compares are without them.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
RAW = ROOT / "tests" / "guest_form" / "raw"
TREE = ROOT / "tests" / "guest_form" / "tree"
# What the script is (the copy that is run has no CR).
SCRIPTS = ["switch/mark_stores.sh"]


def text(path):
    return path.read_bytes().replace(b"\r\n", b"\n").decode("utf-8")


def put(path, content):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(content.encode("utf-8"))


def mark(work):
    done = subprocess.run(["bash", str(work / "repo" / "switch" / "mark_stores.sh"), str(work / "tree")],
                          capture_output=True, text=True)
    if done.returncode != 0:
        sys.exit(f"mark_stores.sh failed ({done.returncode}):\n{done.stdout}{done.stderr}")
    return done.stdout


def files(folder):
    return {p.name: text(p) for p in sorted(folder.iterdir()) if p.is_file()}


def main():
    update = "--update" in sys.argv[1:]
    failures = []

    def check(condition, message):
        if not condition:
            failures.append(message)

    with tempfile.TemporaryDirectory(prefix="guest_form_") as temporary:
        work = pathlib.Path(temporary)
        for name in SCRIPTS:
            if (ROOT / name).exists():
                put(work / "repo" / name, text(ROOT / name))
        for source in sorted(RAW.iterdir()):
            put(work / "tree" / source.name, text(source))

        said = mark(work)
        made = files(work / "tree")
        if update:
            if TREE.exists():
                shutil.rmtree(TREE)
            for name, content in made.items():
                put(TREE / name, content)
            print(f"guest_form_passes_test: wrote {len(made)} files to {TREE.relative_to(ROOT)}")
        kept = files(TREE) if TREE.exists() else {}
        check(sorted(made) == sorted(kept), f"the script made {sorted(made)}, tests/guest_form/tree has {sorted(kept)}")
        for name in made:
            if name in kept and made[name] != kept[name]:
                theirs, ours = kept[name].split("\n"), made[name].split("\n")
                at = next((i for i, (a, b) in enumerate(zip(theirs, ours)) if a != b), min(len(theirs), len(ours)))
                check(False, f"{name} differs from tests/guest_form/tree at line {at + 1}:\n"
                             f"    tree:   {theirs[at] if at < len(theirs) else '(ends)'}\n"
                             f"    script: {ours[at] if at < len(ours) else '(ends)'}\n"
                             f"  (python3 -B tests/guest_form_passes_test.py --update, when the script was changed on purpose)")

        # A second run changes nothing and says so.
        again = mark(work)
        check(files(work / "tree") == made, "a second run of mark_stores.sh changed the tree")
        check(" 0 files changed now" in again, f"a second run still found files to change: {again.strip()}")

        code = made.get("ppc_recomp.0.cpp", "")
        lines = code.split("\n")

        def count(line):
            return sum(1 for l in lines if l == line)

        # The frame's chain is a stack store: stwu r1,-N(r1) five times and stwux r1,r1,r12 once ...
        check(count("\tPPC_SP_STORE_U32(ea, ctx.r1.u32);") == 6, "the six stores of the frame's chain are not PPC_SP_STORE_U32")
        # ... and r1's value stored through another register's ea (stwu r1,4(r3)) is not.
        check(count("\tPPC_STORE_U32(ea, ctx.r1.u32);") == 1, "stwu r1,4(r3) is not left as PPC_STORE_U32")
        check("1 left)" in said, f"the script's line does not say that one chain store is left: {said.strip()}")
        # A store through ea of another value, and an index with r1 second, keep the watch's mark.
        check(count("\tPPC_STORE_U32(ea, r11.u32);") == 2, "a store through ea of another register's value was renamed")
        check(count("\tPPC_STORE_U32(ctx.r7.u32 + ctx.r1.u32, ctx.r5.u32);") == 1, "an address with r1 second was renamed")
        check(count("\tPPC_SP_STORE_U32(ctx.r1.u32 + ctx.r6.u32, ctx.r5.u32);") == 1, "an index from r1 is not a stack store")
        check(count("\tPPC_SP_STORE_U32(ctx.r1.u32 + -8, r12.u32);") == 2, "an offset from r1 is not a stack store")
        check(count("\tr12.u64 = PPC_SP_LOAD_U32(ctx.r1.u32 + -8);") == 2, "an offset from r1 is not a stack load")
        # The stores the recompiler writes as calls go through the macros, from PPC_GB.
        check(sum(1 for l in lines if l.startswith("\tPPC_STORE_V128((simde__m128i*)(PPC_GB + ")) == 2, "stvx is not PPC_STORE_V128 from PPC_GB")
        check(sum(1 for l in lines if "PPC_CAS_U32(reinterpret_cast<uint32_t*>(PPC_GB + " in l) == 1, "stwcx. is not PPC_CAS_U32")
        check(sum(1 for l in lines if "PPC_CAS_U64(reinterpret_cast<uint64_t*>(PPC_GB + " in l) == 1, "stdcx. is not PPC_CAS_U64")
        check(count("\tPPC_ZERO(PPC_GB + ((ctx.r5.u32) & ~31), 0, 32);") == 1, "dcbz is not PPC_ZERO")
        check(not any("(base + " in l for l in lines), "an address still starts from the plain base")
        check("MW2_PPC_MEMORY_FORM" in made.get("ppc_stores_marked.cpp", ""), "the marker does not carry the library's form")
        # The barriers of a build with plain memory: one where each function starts, one after each label and
        # after each ordering instruction's comment, and none twice.
        barrier = "\tPPC_GUEST_BARRIER();"
        labels = [i for i, l in enumerate(lines) if l.startswith("loc_") and l.endswith(":")]
        ordering = [i for i, l in enumerate(lines)
                    if l.split(" ")[:2] in (["\t//", "sync"], ["\t//", "lwsync"], ["\t//", "eieio"], ["\t//", "db16cyc"])]
        check(count("\tPPC_GUEST_ENTRY();") == count("\tPPC_FUNC_PROLOGUE();") == 17, "not every function has its PPC_GUEST_ENTRY()")
        check(len(labels) == 17 and len(ordering) == 6, f"the tree has {len(labels)} labels and {len(ordering)} ordering instructions, not 17 and 6")
        check(all(lines[i + 1] == barrier for i in labels + ordering), "a label or an ordering instruction is not followed by its barrier")
        check(count(barrier) == len(labels) + len(ordering), "a barrier is somewhere else, or twice")
        saved = [i for i, l in enumerate(lines) if l == "\tPPC_GUEST_SETJMP();"]
        check(len(saved) == 2 and all(lines[i + 1] == "\tenv = ctx;" for i in saved) and count("\tenv = ctx;") == 2,
              "the context is not handed to the barrier before it is saved for setjmp, in both functions that call it")
        header = made.get("ppc_context.h", "").split("\n")
        check("#define PPC_FUNC(x) void x(PPCContext& __restrict PPC_CONTEXT_ATTRIBUTE ctx, uint8_t* base)" in header and
              "typedef void PPCFunc(struct PPCContext& __restrict__ PPC_CONTEXT_ATTRIBUTE ctx, uint8_t* base);" in header and
              header.count("#ifndef PPC_CONTEXT_ATTRIBUTE") == 1,
              "ppc_context.h does not take the build's attribute of the context's parameter")

    if failures:
        print("guest_form_passes_test: FAILED")
        for failure in failures:
            print(" -", failure)
        sys.exit(1)
    print("guest_form_passes_test: the script makes tests/guest_form/tree of tests/guest_form/raw, and nothing more of it again")


if __name__ == "__main__":
    main()
