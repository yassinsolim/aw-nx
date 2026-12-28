"""The job worker's nap (switch/job_nap.sh): the one line goes under each tree's own scan-end label with that tree's
own registers, its declaration before the first function, a second run changes nothing, and a tree whose label is not
there says so on stderr without stopping the build. The real script over made-up files in a temporary folder: no game,
no recompiler, no compiler."""
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NAP_SH = ROOT / "switch" / "job_nap.sh"
DECLARE = 'extern "C" void mw2_job_nap();\n'
# The label, the register the scan's first type is in and the one with the shared word's address.
TREES = {
    "ppc_aw": ("loc_825E1C80", "ctx.r27", "ctx.r28"),
    "ppc_aw_mp": ("loc_8227DBC8", "r28", "r29"),
    "ppc_aw_mp_tu17": ("loc_8227E6DC", "r28", "r30"),
}
HEAD = '#include "ppc_recomp_shared.h"\n\n'
PLAIN = (HEAD + "__attribute__((alias(\"__imp__sub_82000000\"))) PPC_WEAK_FUNC(sub_82000000);\n"
         "PPC_FUNC_IMPL(__imp__sub_82000000) {\n\tgoto loc_82000010;\nloc_82000010:\n\treturn;\n}\n")


def worker(label, declare="", nap=""):
    return (HEAD + declare + "__attribute__((alias(\"__imp__sub_82400000\"))) PPC_WEAK_FUNC(sub_82400000);\n"
            f"PPC_FUNC_IMPL(__imp__sub_82400000) {{\n\tgoto {label};\n{label}:\n{nap}\tctx.r11.u64 = 0;\n}}\n")


def nap_of(tree):
    _, first, word = TREES[tree]
    return (f"\tif ({first}.s32 != 0 && PPC_LOAD_U32({word}.u32) == {first}.u32) mw2_job_nap();"
            " // switch/job_nap.sh\n")


class JobNapTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)

    def tree(self, name, *files):
        d = self.tmp / name
        d.mkdir()
        for number, text in enumerate(files):
            (d / f"ppc_recomp.{number}.cpp").write_bytes(text.encode())
        return d

    def run_on(self, d):
        r = subprocess.run(["bash", str(NAP_SH), str(d)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r

    def texts(self, d):
        return [p.read_bytes().decode() for p in sorted(d.iterdir())]

    def test_each_tree_gets_its_own_line_once_and_a_second_run_writes_nothing(self):
        for name, (label, _, _) in TREES.items():
            with self.subTest(name):
                d = self.tree(name, PLAIN, worker(label))
                self.assertEqual(self.run_on(d).stderr, "")
                want = [PLAIN, worker(label, DECLARE, nap_of(name))]
                self.assertEqual(self.texts(d), want)
                before = [p.stat().st_mtime_ns for p in sorted(d.iterdir())]
                self.assertEqual(self.run_on(d).stderr, "")
                self.assertEqual(self.texts(d), want)
                self.assertEqual([p.stat().st_mtime_ns for p in sorted(d.iterdir())], before)

    def test_a_tree_without_its_label_is_left_alone_and_said(self):
        # another tree's label is not this one's: its registers would be wrong there
        other = worker(TREES["ppc_aw"][0])
        d = self.tree("ppc_aw_mp_tu17", PLAIN, other)
        self.assertIn("ppc_aw_mp_tu17: expected 1 nap, found 0", self.run_on(d).stderr)
        self.assertEqual(self.texts(d), [PLAIN, other])

    def test_another_titles_tree_is_not_touched(self):
        text = worker(TREES["ppc_aw"][0])
        d = self.tree("ppc_mw2", text)
        self.assertEqual(self.run_on(d).stderr, "")
        self.assertEqual(self.texts(d), [text])


if __name__ == "__main__":
    unittest.main()
