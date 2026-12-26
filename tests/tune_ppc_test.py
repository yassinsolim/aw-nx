"""The compile-time hint of the script interpreter (switch/tune_ppc.sh): the barrier goes after each of a tree's
dispatch labels and nowhere else, a second run changes nothing, and a tree whose labels are not all there says so on
stderr without stopping the build. Before the message a recompiler output with other labels gave a program without
the hint and a build log that only said `0 barriers in place`. The real script over made-up files in a temporary
folder: no game, no recompiler, no compiler."""
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TUNE_SH = ROOT / "switch" / "tune_ppc.sh"
BARRIER = '\t__asm__ __volatile__("" :: "r"(&ctx) : "memory"); // switch/tune_ppc.sh\n'
LABELS = {
    "ppc_aw": ("loc_82442D6C", "loc_82442D70"),
    "ppc_aw_mp": ("loc_82452A78", "loc_82452A7C"),
    "ppc_aw_mp_tu17": ("loc_82426A04", "loc_82426A08", "loc_82426A0C"),
}
PLAIN = ("PPC_FUNC_IMPL(__imp__sub_82000000) {\n"
         "loc_82000010:\n"
         "\tctx.r3.u64 = ctx.r4.u64;\n"
         "\tgoto loc_82000010;\n"
         "}\n")


def function(labels, barrier=""):
    """A recompiled function as far as the script reads it: each label on a line of its own, one guest
    instruction under it and a jump back to it. `barrier` is the line expected under each label."""
    text = "PPC_FUNC_IMPL(__imp__sub_82400000) {\n\tPPC_FUNC_PROLOGUE();\n"
    for label in labels:
        text += f"{label}:\n{barrier}\t// lbz r11,0(r30)\n\tctx.r11.u64 = PPC_LOAD_U8(ctx.r30.u32 + 0);\n"
    for label in labels:
        text += f"\tif (ctx.cr6.gt) goto {label};\n"
    return text + "}\n"


class TuneTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)

    def tree(self, name, files):
        d = self.tmp / name
        d.mkdir(parents=True)
        for number, text in enumerate(files):
            (d / f"ppc_recomp.{number}.cpp").write_bytes(text.encode())
        return d

    def tune(self, *dirs):
        return subprocess.run(["bash", str(TUNE_SH), *map(str, dirs)], capture_output=True, text=True)

    def texts(self, d):
        return {p.name: p.read_bytes().decode() for p in sorted(d.iterdir())}

    def test_each_label_of_each_tree_gets_one_barrier_and_nothing_is_said_on_stderr(self):
        for name, labels in LABELS.items():
            with self.subTest(name):
                d = self.tree(name, [PLAIN, function(labels)])
                r = self.tune(d)
                self.assertEqual(r.returncode, 0)
                self.assertEqual(r.stdout, f"{d}: 1 files changed now, {len(labels)} barriers in place\n")
                self.assertEqual(r.stderr, "")
                self.assertEqual(self.texts(d), {"ppc_recomp.0.cpp": PLAIN,
                                                 "ppc_recomp.1.cpp": function(labels, BARRIER)})

    def test_a_second_run_writes_nothing(self):
        d = self.tree("ppc_aw_mp_tu17", [PLAIN, function(LABELS["ppc_aw_mp_tu17"])])
        self.tune(d)
        before = {p.name: (p.read_bytes(), p.stat().st_mtime_ns, p.stat().st_ino) for p in d.iterdir()}
        r = self.tune(d)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, f"{d}: 0 files changed now, 3 barriers in place\n")
        self.assertEqual(r.stderr, "")
        self.assertEqual({p.name: (p.read_bytes(), p.stat().st_mtime_ns, p.stat().st_ino) for p in d.iterdir()},
                         before)

    def test_a_label_on_the_last_line_gets_its_barrier_too(self):
        text = "PPC_FUNC_IMPL(__imp__sub_82400000) {\nloc_82442D6C:\n\tctx.r3.u64 = 0;\nloc_82442D70:\n"
        d = self.tree("ppc_aw", [text])
        r = self.tune(d)
        self.assertEqual(r.stderr, "")
        self.assertEqual(self.texts(d)["ppc_recomp.0.cpp"],
                         "PPC_FUNC_IMPL(__imp__sub_82400000) {\nloc_82442D6C:\n" + BARRIER
                         + "\tctx.r3.u64 = 0;\nloc_82442D70:\n" + BARRIER)

    def test_a_missing_label_is_said_on_stderr_and_the_build_goes_on(self):
        labels = LABELS["ppc_aw_mp_tu17"][:2]
        d = self.tree("ppc_aw_mp_tu17", [PLAIN, function(labels)])
        r = self.tune(d)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, f"{d}: 1 files changed now, 2 barriers in place\n")
        lines = r.stderr.splitlines()
        self.assertEqual(len(lines), 1, r.stderr)
        for words in ("ppc_aw_mp_tu17", "expected 3 barriers", "found 2", "the recompiler's output changed",
                      "hint was not fully applied"):
            self.assertIn(words, lines[0])
        self.assertEqual(self.texts(d)["ppc_recomp.1.cpp"], function(labels, BARRIER))
        again = self.tune(d)
        self.assertEqual(again.returncode, 0)
        self.assertEqual(again.stdout, f"{d}: 0 files changed now, 2 barriers in place\n")
        self.assertEqual(again.stderr, r.stderr)

    def test_a_tree_with_none_of_its_labels_is_left_alone_and_said_on_stderr(self):
        # the campaign's labels are not multiplayer's: a tree is tuned at its own labels only
        files = [PLAIN, function(LABELS["ppc_aw"])]
        d = self.tree("ppc_aw_mp", files)
        r = self.tune(d)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, f"{d}: 0 files changed now, 0 barriers in place\n")
        lines = r.stderr.splitlines()
        self.assertEqual(len(lines), 1, r.stderr)
        for words in ("ppc_aw_mp:", "expected 2 barriers", "found 0", "the recompiler's output changed",
                      "hint was not applied"):
            self.assertIn(words, lines[0])
        self.assertEqual(self.texts(d), {"ppc_recomp.0.cpp": files[0], "ppc_recomp.1.cpp": files[1]})

    def test_more_barriers_than_expected_are_said_too(self):
        labels = LABELS["ppc_aw"]
        d = self.tree("ppc_aw", [function(labels), function(labels)])
        r = self.tune(d)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, f"{d}: 2 files changed now, 4 barriers in place\n")
        lines = r.stderr.splitlines()
        self.assertEqual(len(lines), 1, r.stderr)
        for words in ("ppc_aw:", "expected 2 barriers", "found 4", "the recompiler's output changed"):
            self.assertIn(words, lines[0])
        self.assertNotIn("was not", lines[0])

    def test_of_two_trees_only_the_one_that_differs_is_named(self):
        whole = self.tree("ppc_aw", [function(LABELS["ppc_aw"])])
        short = self.tree("ppc_aw_mp_tu17", [function(LABELS["ppc_aw_mp_tu17"][2:])])
        r = self.tune(whole, short)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, f"{whole}: 1 files changed now, 2 barriers in place\n"
                                   f"{short}: 1 files changed now, 1 barriers in place\n")
        lines = r.stderr.splitlines()
        self.assertEqual(len(lines), 1, r.stderr)
        self.assertIn("ppc_aw_mp_tu17: expected 3 barriers, found 1", lines[0])

    def test_a_tree_without_a_hint_is_not_read_and_nothing_is_said_on_stderr(self):
        files = [function(LABELS["ppc_aw"] + LABELS["ppc_aw_mp"] + LABELS["ppc_aw_mp_tu17"])]
        d = self.tree("ppc_mw2", files)
        r = self.tune(d)
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout, f"{d}: nothing tuned (no hint for this tree)\n")
        self.assertEqual(r.stderr, "")
        self.assertEqual(self.texts(d), {"ppc_recomp.0.cpp": files[0]})


if __name__ == "__main__":
    unittest.main()
