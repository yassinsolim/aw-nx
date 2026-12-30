"""The stamp that ties a recompiled ppc_* tree to the tools that made it, and the
link-time look at the counter read it is about (switch/ppc_stamp.sh,
switch/check_timebase.sh). Before the stamp switch/build.sh skipped the recompile
whenever the folder existed, so updating from v0.3.3 by `git pull` plus the same
setup.sh relinked game code whose mftb still read the ARM counter raw -- and CNTVCT
is not enabled for the Switch's homebrew context, so the program trapped at its
start. A fake repository and a fake objdump: no game, no console, no toolchain."""
import hashlib
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STAMP_SH = ROOT / "switch" / "ppc_stamp.sh"
GUARD_SH = ROOT / "switch" / "check_timebase.sh"
VERSION = "2"
COMMIT = "ddd128bcca99fe8bfbb99bea583c972351fa6ace"
NO_STAMP = ("The recompiled game code in {f} has no .recomp-stamp: an older version of the tools "
            "made it, or a recompile stopped part-way; making it again (about 5 minutes).")
OLDER = ("The recompiled game code in {f} was made by an older version of the tools; "
         "making it again (about 5 minutes).")


def run(cmd, env=None, **kwargs):
    e = dict(os.environ)
    e.update(env or {})
    return subprocess.run(cmd, capture_output=True, text=True, env=e, **kwargs)


def fake_objdump(dir, body):
    """An objdump that prints `body`'s shell as its disassembly (and exits with its status)."""
    p = Path(dir) / "objdump"
    p.write_text("#!/bin/sh\n" + body + "\n")
    p.chmod(0o755)
    return p


class FakeRepo:
    """The repository's part of the stamp's decision: build.sh's two lines, the
    patch, and the real ppc_stamp.sh working over them."""

    def __init__(self, path):
        self.path = Path(path)
        (self.path / "patches").mkdir(parents=True)
        patch = "the repository's patch to the recompiler\n"
        (self.path / "patches/xenonrecomp-mw2.patch").write_text(patch)
        self.patch_sha = hashlib.sha256(patch.encode()).hexdigest()
        (self.path / "build.sh").write_text(f"RECOMP_STAMP_VERSION={VERSION}\nXENON_COMMIT={COMMIT}\n")
        (self.path / "switch").mkdir()
        shutil.copy(STAMP_SH, self.path / "switch" / "ppc_stamp.sh")

    def ppc(self, name):
        d = self.path / name
        d.mkdir(parents=True, exist_ok=True)
        return d

    def stamp_sh(self):
        return str(self.path / "switch" / "ppc_stamp.sh")

    def need(self, ppc):
        return run(["bash", self.stamp_sh(), "need", str(self.path), str(ppc)])

    def write(self, ppc, commit=COMMIT):
        r = run(["bash", self.stamp_sh(), "write", str(self.path), str(ppc), commit])
        r.check_returncode()
        return ppc / ".recomp-stamp"


class StampTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = FakeRepo(tmp.name)
        self.ppc = self.repo.ppc("ppc_aw_mp_tu17")

    def test_a_folder_that_is_not_there_needs_no_explaining(self):
        r = self.repo.need(self.repo.path / "ppc_aw")   # never made: silent, recompile
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, "")

    def test_a_current_folder_is_skipped_in_silence(self):
        self.repo.write(self.ppc)
        r = self.repo.need(self.ppc)                    # exit 1: build.sh keeps its skip
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stdout, "")

    def test_the_stamp_is_the_three_facts(self):
        stamp = self.repo.write(self.ppc)
        self.assertEqual(stamp.read_text(),
                         f"stamp {VERSION}\nrecompiler {COMMIT}\nrecompiler-patch {self.repo.patch_sha}\n")
        self.assertFalse((self.ppc / ".recomp-stamp.tmp").exists())

    def test_a_folder_with_no_stamp_is_made_again(self):
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, NO_STAMP.format(f="ppc_aw_mp_tu17") + "\n")

    def test_an_older_stamp_says_older_tools(self):
        stamp = self.repo.write(self.ppc)
        stamp.write_text(stamp.read_text().replace(f"stamp {VERSION}", "stamp 1"))
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, OLDER.format(f="ppc_aw_mp_tu17") + "\n")

    def test_a_changed_patch_makes_the_tree_stale_too(self):
        self.repo.write(self.ppc)
        (self.repo.path / "patches/xenonrecomp-mw2.patch").write_text("the patch grew a line\n")
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertIn("older version of the tools", r.stdout)

    def test_a_stamp_with_windows_line_endings_is_current(self):
        stamp = self.repo.write(self.ppc)
        stamp.write_bytes(stamp.read_text().replace("\n", "\r\n").encode())
        self.assertEqual(self.repo.need(self.ppc).returncode, 1)

    def whole_tree(self, source):
        (self.ppc / "ppc_recomp.0.cpp").write_text(source)
        (self.ppc / "stubs_generated.cpp").write_text("// stubs\n")

    def test_a_whole_tree_that_already_has_the_timebase_call_is_stamped_not_remade(self):
        self.whole_tree("ctx.r3.u64 = PPC_QUERY_TIMEBASE();\n")
        r = self.repo.need(self.ppc)
        self.assertEqual((r.returncode, r.stdout), (1, ""))
        self.assertEqual((self.ppc / ".recomp-stamp").read_text(),
                         f"stamp {VERSION}\nrecompiler {COMMIT}\nrecompiler-patch {self.repo.patch_sha}\n")

    def test_a_tree_with_the_raw_read_is_not_adopted(self):
        self.whole_tree("ctx.r3.u64 = __rdtsc();\nPPC_QUERY_TIMEBASE();\n")
        r = self.repo.need(self.ppc)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, NO_STAMP.format(f="ppc_aw_mp_tu17") + "\n")
        self.assertFalse((self.ppc / ".recomp-stamp").exists())

    def test_a_tree_stopped_before_its_last_step_is_not_adopted(self):
        self.whole_tree("ctx.r3.u64 = PPC_QUERY_TIMEBASE();\n")
        (self.ppc / "stubs_generated.cpp").unlink()
        self.assertEqual(self.repo.need(self.ppc).returncode, 0)

    def test_a_missing_patch_is_an_error_not_a_stale_tree(self):
        (self.repo.path / "patches/xenonrecomp-mw2.patch").unlink()
        self.assertEqual(self.repo.need(self.ppc).returncode, 2)


def git(cwd, *args):
    r = run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-c", "commit.gpgsign=false",
             "-C", str(cwd), *args])
    r.check_returncode()
    return r.stdout.strip()


def xenon_checkout(path, commits):
    """A small git repository standing in for XenonRecomp/, `commits` commits deep;
    returns every commit it made, oldest first, HEAD last."""
    path.mkdir()
    git(path, "init", "-q")
    made = []
    for i in range(commits):
        (path / "CMakeLists.txt").write_text(f"# revision {i}\n")
        git(path, "add", "CMakeLists.txt")
        git(path, "commit", "-q", "-m", f"revision {i}")
        made.append(git(path, "rev-parse", "HEAD"))
    return made


class RecompilerCommitTest(unittest.TestCase):
    """What the stamp says about the XenonRecomp that ran (review of the stale-recompile
    guard, F4): its real HEAD, not build.sh's pin. switch/recomp.sh asks `ppc_stamp.sh
    commit` before it recompiles and hands the answer to `ppc_stamp.sh write`; the
    recompiler itself is not run here, `recompile` does just those two steps. The
    repository is itself a git repository, as a clone is: a folder that is no checkout
    must not read the repository's HEAD."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = FakeRepo(tmp.name)
        git(self.repo.path, "init", "-q")
        self.xenon = self.repo.path / "XenonRecomp"
        self.ppc = self.repo.ppc("ppc_aw")

    def pin(self, commit):
        (self.repo.path / "build.sh").write_text(f"RECOMP_STAMP_VERSION={VERSION}\nXENON_COMMIT={commit}\n")

    def commit_step(self, **env):
        return run(["bash", self.repo.stamp_sh(), "commit", str(self.repo.path), str(self.xenon)], env=env)

    def recompile(self, **env):
        """recomp.sh's two calls, with its `set -e` between them."""
        r = run(["bash", "-c",
                 'set -euo pipefail\n'
                 'head=$(bash "$1" commit "$2" "$3")\n'
                 'bash "$1" write "$2" "$4" "$head"',
                 "x", self.repo.stamp_sh(), str(self.repo.path), str(self.xenon), str(self.ppc)], env=env)
        return r

    def stamp_text(self, commit):
        return f"stamp {VERSION}\nrecompiler {commit}\nrecompiler-patch {self.repo.patch_sha}\n"

    def test_a_checkout_at_the_pin_is_stamped_with_the_pin(self):
        pinned = xenon_checkout(self.xenon, 2)[-1]
        self.pin(pinned)
        r = self.recompile()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.ppc / ".recomp-stamp").read_text(), self.stamp_text(pinned))
        self.assertEqual(self.repo.need(self.ppc).returncode, 1)   # current: build.sh links it

    def test_a_checkout_at_another_commit_stops_before_the_recompile(self):
        old, new = xenon_checkout(self.xenon, 2)
        self.pin(old)                                  # the checkout moved on, or the pin was bumped
        r = self.recompile()
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stdout, "")
        self.assertIn(new, r.stderr)
        self.assertIn(old, r.stderr)
        self.assertIn("delete the XenonRecomp folder", r.stderr)
        self.assertIn("XENON_USE_AS_IS=1", r.stderr)
        self.assertEqual(len(r.stderr.strip().splitlines()), 1)   # one clear line
        self.assertFalse((self.ppc / ".recomp-stamp").exists())

    def test_an_explicit_override_recompiles_and_stamps_the_real_commit(self):
        old, new = xenon_checkout(self.xenon, 2)
        self.pin(old)
        r = self.recompile(XENON_USE_AS_IS="1")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.ppc / ".recomp-stamp").read_text(), self.stamp_text(new))
        self.assertIn(new[:12], r.stderr)
        self.assertIn(old[:12], r.stderr)

    def test_an_override_is_stale_for_build_sh_and_says_why_once_per_build(self):
        old, new = xenon_checkout(self.xenon, 2)
        self.pin(old)
        self.recompile(XENON_USE_AS_IS="1").check_returncode()
        r = self.repo.need(self.ppc)                   # what build.sh asks: recompile, as for any stale stamp
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, ("The recompiled game code in ppc_aw was made with XenonRecomp at "
                                    f"{new[:12]}, not the pinned {old[:12]}; making it again (about 5 minutes).\n"))

    def test_a_folder_that_is_no_checkout_is_used_as_before_and_stamped_unknown(self):
        self.xenon.mkdir()
        (self.xenon / "CMakeLists.txt").write_text("# a copied tree\n")
        self.pin(COMMIT)                               # inside a git repository, which must not be read
        r = self.recompile()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stderr, "")
        self.assertEqual((self.ppc / ".recomp-stamp").read_text(), self.stamp_text("unknown"))
        r = self.repo.need(self.ppc)                   # no recompile on every build
        self.assertEqual((r.returncode, r.stdout), (1, ""))

    def test_a_checkout_that_git_cannot_read_is_used_as_before(self):
        self.xenon.mkdir()
        (self.xenon / ".git").write_text("gitdir: /nonexistent\n")
        self.pin(COMMIT)
        r = self.recompile()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.ppc / ".recomp-stamp").read_text(), self.stamp_text("unknown"))

    def test_a_checkout_that_git_cannot_read_says_so_on_one_line_and_is_stamped_unknown(self):
        self.xenon.mkdir()
        (self.xenon / ".git").write_text("")
        self.pin(COMMIT)
        r = self.commit_step()
        self.assertEqual((r.returncode, r.stdout), (0, "unknown\n"))
        self.assertIn("could not be read", r.stderr)
        self.assertIn("stamped as unknown", r.stderr)
        self.assertIn("fatal", r.stderr)                # git's own message travels with it
        self.assertEqual(len(r.stderr.strip().splitlines()), 1)

    def test_recomp_sh_asks_before_it_recompiles_and_stamps_what_it_was_told(self):
        # The asking is in build_recompiler (switch/build_recompiler.sh), which recomp.sh
        # calls before it runs the recompiler.
        made = (ROOT / "switch" / "build_recompiler.sh").read_text()
        asks = made.index('XENON_HEAD=$(bash switch/ppc_stamp.sh commit "$REPO" "$XENON")')
        self.assertLess(asks, made.index("step \"patch XenonRecomp"))
        text = (ROOT / "switch" / "recomp.sh").read_text()
        self.assertLess(text.index("\nbuild_recompiler\n"), text.index('"$XENON_EXE" "$TOML"'))
        self.assertIn('bash switch/ppc_stamp.sh write "$REPO" "$PPC" "$XENON_HEAD"', text)


class TimebaseGuardTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.elf = self.dir / "awmp17.elf"
        self.elf.write_text("a linked program\n")

    def check(self, body=None, objdump=None):
        if body is not None:
            objdump = str(fake_objdump(self.dir, body))
        return run(["bash", str(GUARD_SH), str(self.elf)], env={"OBJDUMP": objdump} if objdump else {})

    def test_the_raw_reads_are_named_with_their_number(self):
        r = self.check(body='echo "  1128b40:  d53be048    mrs x8, cntvct_el0"\n'
                            'echo "  1128b50:  d53be049    mrs x9, cntvct_el0"')
        self.assertEqual(r.returncode, 1)
        self.assertIn("2 raw reads of the ARM counter", r.stdout)
        self.assertIn("predates the recompiler's timebase patch", r.stdout)

    def test_the_other_system_registers_pass(self):
        # A working program reads plenty of system registers (measured on a good
        # awmp17.elf: 288 tpidrro_el0, 83 cntpct_el0, 16 fpcr): only the counter
        # the guest cannot have on the Switch is the trap.
        r = self.check(body='echo "mrs x0, tpidrro_el0"\necho "mrs x1, cntpct_el0"\necho "mrs x2, fpcr"')
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, "")

    def test_no_objdump_says_so_and_passes(self):
        r = self.check(objdump="/nonexistent/objdump")
        self.assertEqual(r.returncode, 0)
        self.assertIn("skipped", r.stdout)

    def test_a_disassembler_that_fails_fails_the_build(self):
        r = self.check(body="exit 93")
        self.assertEqual(r.returncode, 1)
        self.assertIn("could not disassemble", r.stdout)

    def test_a_program_that_was_never_linked_is_no_program(self):
        r = run(["bash", str(GUARD_SH), str(self.dir / "never-linked.elf")])
        self.assertEqual(r.returncode, 2)
        self.assertIn("no ", r.stdout)


RECOMP_STUB = """#!/usr/bin/env bash
# what switch/recomp.sh does for this test: make the tree, then stamp it.
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
: > recomp-ran
for t in $TITLES; do
    case "$t" in
        aw)     PPC=ppc_aw ;;
        awmp)   PPC=ppc_aw_mp ;;
        awmp17) PPC=ppc_aw_mp_tu17 ;;
    esac
    rm -rf "$PPC" && mkdir "$PPC"
    echo '/* recompiled */' > "$PPC/ppc_recomp.0.cpp"
    echo '// stubs' > "$PPC/stubs_generated.cpp"
    bash switch/ppc_stamp.sh write "$REPO" "$PPC" "$(sed -n 's/^XENON_COMMIT=//p' build.sh)"
done
"""


class BuildSkipTest(unittest.TestCase):
    """switch/build.sh with everything slow stubbed out (cmake, ninja, the
    recompile, the icon tool): only its decision to recompile or to link is
    under test, which is exactly where the v0.3.3 tree slipped through."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = FakeRepo(tmp.name)
        root = self.repo.path
        for name in ("build.sh", "tune_ppc.sh", "job_nap.sh", "check_timebase.sh"):
            shutil.copy(ROOT / "switch" / name, root / "switch" / name)
        for name, body in (("recomp.sh", RECOMP_STUB), ("build_ppc.sh", "#!/usr/bin/env bash\nexit 0\n"),
                           ("build_mesa.sh", "#!/usr/bin/env bash\nexit 0\n")):
            p = root / "switch" / name
            p.write_text(body)
            p.chmod(0o755)
        (root / "tools").mkdir()
        (root / "tools" / "nro_icon.py").write_text("# stub\n")
        self.fakebin = root / "fakebin"
        self.fakebin.mkdir()
        for tool in ("cmake", "ninja"):
            p = self.fakebin / tool
            p.write_text("#!/bin/sh\nexit 0\n")
            p.chmod(0o755)
        nvk = root / "nvk"
        (nvk / "lib").mkdir(parents=True)
        (nvk / "lib" / "libvulkan.a").write_text("!<arch>\n")
        out = root / "out" / "switch-awmp17"
        out.mkdir(parents=True)
        (out / "awmp17.elf").write_text("a linked program\n")
        (out / "awmp17.nro").write_text("NAO\n")
        self.nvk = nvk

    def build_sh(self, **env):
        e = {"TITLE": "awmp17", "JOBS": "1", "NVK_SDK": str(self.nvk),
             "DEVKITPRO": str(self.repo.path / "no-devkit"),
             "PATH": str(self.fakebin) + os.pathsep + os.environ["PATH"],
             # the guard has its own tests; here the fake .elf is no .elf to disassemble
             "OBJDUMP": "/nonexistent/objdump"}
        e.update(env)
        return run(["bash", str(self.repo.path / "switch" / "build.sh")], env=e, cwd=str(self.repo.path))

    def ran(self):
        return (self.repo.path / "recomp-ran").exists()

    def stamp(self):
        return self.repo.path / "ppc_aw_mp_tu17" / ".recomp-stamp"

    def test_a_tree_that_is_not_there_is_compiled(self):
        r = self.build_sh()
        r.check_returncode()
        self.assertTrue(self.ran())
        self.assertNotIn("about 5 minutes", r.stdout)

    def test_a_stamped_tree_is_only_linked(self):
        self.build_sh().check_returncode()
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertFalse(self.ran())
        self.assertNotIn("about 5 minutes", r.stdout)

    def test_a_v033_tree_without_a_stamp_is_compiled_again(self):
        # the incident, in miniature: a folder from before the stamp, about to
        # be relinked into a program that traps at start.
        self.build_sh().check_returncode()
        self.stamp().unlink()
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertTrue(self.ran())
        self.assertIn(NO_STAMP.format(f="ppc_aw_mp_tu17"), r.stdout)

    def test_a_tree_of_an_older_stamp_is_compiled_again(self):
        self.build_sh().check_returncode()
        self.stamp().write_text(self.stamp().read_text().replace(f"stamp {VERSION}", "stamp 1"))
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertTrue(self.ran())
        self.assertIn(OLDER.format(f="ppc_aw_mp_tu17"), r.stdout)

    def test_a_program_with_the_raw_read_does_not_ship(self):
        # the backstop, through the real build.sh: even a stamped tree whose
        # link still reads the counter never gets as far as the icon.
        obj = fake_objdump(self.fakebin, 'echo "mrs x8, cntvct_el0"')
        r = self.build_sh(OBJDUMP=str(obj))
        self.assertEqual(r.returncode, 1)
        self.assertIn("raw reads of the ARM counter", r.stdout)
        self.assertIn("and run switch/build.sh again", r.stdout)

    def test_a_whole_tree_with_the_timebase_call_is_linked_without_a_recompile(self):
        self.build_sh().check_returncode()
        (self.repo.path / "ppc_aw_mp_tu17" / "ppc_recomp.0.cpp").write_text("x = PPC_QUERY_TIMEBASE();\n")
        self.stamp().unlink()
        (self.repo.path / "recomp-ran").unlink()
        r = self.build_sh()
        r.check_returncode()
        self.assertFalse(self.ran())
        self.assertNotIn("about 5 minutes", r.stdout)
        self.assertTrue(self.stamp().exists())

    def test_a_stamp_script_that_fails_stops_the_build_instead_of_skipping(self):
        self.build_sh().check_returncode()
        (self.repo.path / "recomp-ran").unlink()
        (self.repo.path / "patches/xenonrecomp-mw2.patch").unlink()
        r = self.build_sh()
        self.assertEqual(r.returncode, 1)
        self.assertIn("ppc_stamp.sh failed (2)", r.stderr)
        self.assertFalse(self.ran())


if __name__ == "__main__":
    unittest.main()
