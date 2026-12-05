"""The patch that lets the Homebrew Menu's NSP start homebrew with the fourth core (switch/dev/hbl_core3.py): the
ThreadInfo words it finds in an NPDM's two kernel capability lists, what it raises, the word Sphaira's forwarder has,
what --show leaves alone, and what it refuses."""
import contextlib
import importlib.util
import io
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("hbl_core3", ROOT / "switch/dev/hbl_core3.py")
hbl_core3 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hbl_core3)

HBL = 0x020073B7        # hbl.nsp: priorities 28 to 59, cores 0 to 2
RAISED = 0x030073B7     # the same priorities, cores 0 to 3
FORWARDER = 0x030073F7  # Sphaira's CPU Cores 4: priorities 28 to 63, cores 0 to 3
OTHER = 0x0000A00F      # a capability that is no ThreadInfo (its low four bits are not 0111)


def npdm(acid_caps, aci0_caps):
    """main.npdm: META (the ACI0 and ACID offsets and sizes at 0x70), ACI0 (its kernel capabilities at +0x40, their
    offset and size at +0x30), ACID (a signature and key of 0x200 bytes, 'ACID', the capabilities at +0x240, their
    offset and size at +0x230)."""
    aci0 = bytearray(0x40 + 4 * len(aci0_caps))
    aci0[0:4] = b"ACI0"
    struct.pack_into("<II", aci0, 0x30, 0x40, 4 * len(aci0_caps))
    for i, cap in enumerate(aci0_caps):
        struct.pack_into("<I", aci0, 0x40 + 4 * i, cap)
    acid = bytearray(0x240 + 4 * len(acid_caps))
    acid[0x200:0x204] = b"ACID"
    struct.pack_into("<II", acid, 0x230, 0x240, 4 * len(acid_caps))
    for i, cap in enumerate(acid_caps):
        struct.pack_into("<I", acid, 0x240 + 4 * i, cap)
    meta = bytearray(0x80)
    meta[0:4] = b"META"
    aci0_at = len(meta)
    acid_at = aci0_at + len(aci0)
    struct.pack_into("<IIII", meta, 0x70, aci0_at, len(aci0), acid_at, len(acid))
    return bytes(meta + aci0 + acid)


def nsp(files):
    """A PFS0: the 0x10-byte header, one 0x18-byte entry for each file, the names, the files."""
    names = b"".join(name.encode() + b"\0" for name in files)
    header = b"PFS0" + struct.pack("<III", len(files), len(names), 0)
    entries, name_at, offset = b"", 0, 0
    for name, content in files.items():
        entries += struct.pack("<QQII", offset, len(content), name_at, 0)
        name_at += len(name) + 1
        offset += len(content)
    return header + entries + names + b"".join(files.values())


def hbl(acid_caps=(0x0000001F, HBL, OTHER), aci0_caps=(0x0000001F, HBL, OTHER)):
    return nsp({"main": b"\x7fELF" + bytes(60), "main.npdm": npdm(acid_caps, aci0_caps)})


def words(data):
    """The two lists of capabilities, from the NSP as a reader of main.npdm finds them."""
    data = bytes(data)
    return [[struct.unpack_from("<I", data, at + 4 * i)[0] for i in range(size // 4)]
            for _, at, size in hbl_core3.capabilities(bytearray(data))]


def run(*arguments):
    """The script's main with these arguments: (what it printed, the exit message or None)."""
    out = io.StringIO()
    old = sys.argv
    sys.argv = ["hbl_core3.py", *arguments]
    exit_message = None
    try:
        with contextlib.redirect_stdout(out):
            hbl_core3.main()
    except SystemExit as stop:
        exit_message = str(stop.code)
    finally:
        sys.argv = old
    return out.getvalue(), exit_message


class HblCore3Test(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.source = os.path.join(self.folder.name, "hbl.nsp")
        self.target = os.path.join(self.folder.name, "hbl_core3.nsp")

    def write(self, data):
        with open(self.source, "wb") as file:
            file.write(data)

    def patched(self):
        with open(self.target, "rb") as file:
            return file.read()

    def test_the_words_mean_what_switchbrew_says(self):
        self.assertEqual(hbl_core3.describe(HBL), "ThreadInfo 0x020073b7, priorities 28 to 59, cores 0 to 2")
        self.assertEqual(hbl_core3.describe(FORWARDER), "ThreadInfo 0x030073f7, priorities 28 to 63, cores 0 to 3")
        self.assertEqual(hbl_core3.FORWARDER_FOUR_CORES, FORWARDER)

    def test_the_capabilities_are_found_in_both_lists(self):
        self.assertEqual(words(hbl()), [[0x1F, HBL, OTHER], [0x1F, HBL, OTHER]])
        self.assertEqual([where for where, _, _ in hbl_core3.capabilities(bytearray(hbl()))], ["ACID", "ACI0"])

    def test_core_3_is_allowed_and_the_priorities_stay(self):
        self.write(hbl())
        said, stop = run(self.source, self.target)
        self.assertIsNone(stop)
        self.assertEqual(words(self.patched()), [[0x1F, RAISED, OTHER], [0x1F, RAISED, OTHER]])
        self.assertIn("core 3 allowed (2 capabilities)", said)
        self.assertIn("ACID: ThreadInfo 0x020073b7", said)
        self.assertIn("ACI0: ThreadInfo 0x020073b7", said)

    def test_only_the_highest_core_changes(self):
        original = hbl()
        self.write(original)
        run(self.source, self.target)
        changed = [i for i, (a, b) in enumerate(zip(original, self.patched())) if a != b]
        self.assertEqual(len(changed), 2)       # one byte in each list: the highest core
        self.assertEqual(len(self.patched()), len(original))

    def test_the_forwarders_word_is_written_whole(self):
        self.write(hbl())
        said, stop = run("--like-forwarder", self.source, self.target)
        self.assertIsNone(stop)
        self.assertEqual(words(self.patched()), [[0x1F, FORWARDER, OTHER], [0x1F, FORWARDER, OTHER]])
        self.assertIn("core 3 allowed (2 capabilities)", said)

    def test_the_forwarders_word_over_a_patched_one(self):
        self.write(hbl((HBL, RAISED), (RAISED, HBL)))
        run("--like-forwarder", self.source, self.target)
        self.assertEqual(words(self.patched()), [[FORWARDER, FORWARDER], [FORWARDER, FORWARDER]])

    def test_show_writes_nothing(self):
        original = hbl()
        self.write(original)
        said, stop = run("--show", self.source)
        self.assertIsNone(stop)
        self.assertEqual(said.count("ThreadInfo 0x020073b7"), 2)
        self.assertFalse(os.path.exists(self.target))
        with open(self.source, "rb") as file:
            self.assertEqual(file.read(), original)

    def test_show_says_what_a_forwarders_nsp_allows(self):
        self.write(hbl((FORWARDER,), (FORWARDER,)))
        said, _ = run("--show", self.source)
        self.assertEqual(said.count("priorities 28 to 63, cores 0 to 3"), 2)

    def test_nothing_is_written_when_core_3_is_there(self):
        self.write(hbl((RAISED, OTHER), (RAISED, OTHER)))
        _, stop = run(self.source, self.target)
        self.assertIn("nothing to change", stop)
        self.assertFalse(os.path.exists(self.target))

    def test_a_word_that_has_core_3_is_not_rewritten_without_like_forwarder(self):
        # The plain patch raises the highest core and nothing else: a word that has core 3 stays what it is, and the
        # word becomes the forwarder's only with --like-forwarder.
        self.write(hbl((FORWARDER,), (FORWARDER,)))
        _, stop = run(self.source, self.target)
        self.assertIn("nothing to change", stop)

    def test_no_thread_info_is_nothing_to_change(self):
        self.write(hbl((OTHER, 0x1F), (OTHER, 0x1F)))
        _, stop = run(self.source, self.target)
        self.assertIn("nothing to change", stop)
        self.assertFalse(os.path.exists(self.target))

    def test_an_nsp_without_the_npdm_or_with_another_layout_is_refused(self):
        self.write(b"NOPE" + bytes(100))
        self.assertIn("not an NSP", run(self.source, self.target)[1])
        self.write(nsp({"main": b"x"}))
        self.assertIn("main.npdm is not in the NSP", run(self.source, self.target)[1])
        broken = bytearray(npdm((HBL,), (HBL,)))
        broken[0:4] = b"XXXX"
        self.write(nsp({"main.npdm": bytes(broken)}))
        self.assertIn("no META header", run(self.source, self.target)[1])
        wrong = bytearray(npdm((HBL,), (HBL,)))
        struct.pack_into("<I", wrong, 0x70, 0x78)    # ACI0 is not where the header says
        self.write(nsp({"main.npdm": bytes(wrong)}))
        self.assertIn("is not where its header says", run(self.source, self.target)[1])

    def test_the_arguments_are_checked(self):
        for arguments in ([], ["a"], ["--show"], ["--show", "a", "b"], ["--show", "--like-forwarder", "a"],
                          ["--unknown", "a", "b"], ["a", "b", "c"]):
            self.assertIn("hbl_core3.py", run(*arguments)[1], arguments)


if __name__ == "__main__":
    unittest.main()
