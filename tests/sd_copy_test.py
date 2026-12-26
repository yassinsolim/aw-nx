"""Your title update and packs onto the SD card (switch/sd_copy.sh, which
switch/setup.sh runs for each package aw_dlc.py lists). A package is kept
there only when it is whole: one a copy left short -- the card filled up, the
PC or the reader was unplugged, a run was stopped with Ctrl+C -- is copied
again by the next run, or the launcher counts the pack as missing and the
game says "Copy it again from your console" every time. No game files: a few
kilobytes of made-up bytes."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SD_COPY = ROOT / "switch" / "sd_copy.sh"


def sd_copy(source, folder):
    return subprocess.run(["bash", str(SD_COPY), str(source), str(folder)], capture_output=True, text=True)


class SdCopy(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.package = self.dir / "pc" / "TU_16L61V2_0000014000000"
        self.package.parent.mkdir()
        self.package.write_bytes(os.urandom(48 * 1024))
        self.dlc = self.dir / "sd" / "aw-nx" / "dlc"
        self.dlc.mkdir(parents=True)
        self.target = self.dlc / self.package.name

    def tearDown(self):
        self.tmp.cleanup()

    def test_copies_a_package_not_there(self):
        result = sd_copy(self.package, self.dlc)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.target.read_bytes(), self.package.read_bytes())

    def test_keeps_a_whole_copy(self):
        self.target.write_bytes(self.package.read_bytes())
        before = self.target.stat().st_mtime_ns
        os.utime(self.target, ns=(before - 10**9, before - 10**9))
        result = sd_copy(self.package, self.dlc)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.target.stat().st_mtime_ns, before - 10**9, "a whole copy was written again")

    def test_copies_again_a_package_cut_short(self):
        # The first run stopped 20 KB into it (a full card, an unplugged reader).
        self.target.write_bytes(self.package.read_bytes()[:20 * 1024])
        result = sd_copy(self.package, self.dlc)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.target.stat().st_size, self.package.stat().st_size,
                         "a package cut short on the card was kept")
        self.assertEqual(self.target.read_bytes(), self.package.read_bytes())

    def test_copies_again_an_empty_file(self):
        # Interrupted before the first byte: cp had made the file and no more.
        self.target.write_bytes(b"")
        result = sd_copy(self.package, self.dlc)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.target.read_bytes(), self.package.read_bytes())

    def test_a_failed_copy_says_so(self):
        # A copy that cannot be made (here, no folder to put it in) stops the
        # run rather than passing over the package.
        result = sd_copy(self.package, self.dir / "no-such-folder")
        self.assertNotEqual(result.returncode, 0)


if __name__ == "__main__":
    unittest.main()
