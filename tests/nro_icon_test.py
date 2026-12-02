"""The Homebrew Menu icon (tools/nro_icon.py, switch/icon.jpg): the committed JPEG is what the Switch takes,
the NRO reader finds an icon where elf2nro puts it, and a build that carries any other icon is refused."""
import contextlib
import importlib.util
import io
import os
import struct
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("nro_icon", ROOT / "tools/nro_icon.py")
nro_icon = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nro_icon)

ICON = (ROOT / "switch/icon.jpg").read_bytes()


def nro(icon, program=b"\0" * 0x200):
    """An NRO as elf2nro writes it: the 0x70-byte header with 'NRO0' at 0x10 and the program's size at 0x18,
    then the asset header (ASET, version, icon, NACP and RomFS as offset/size from its start) and the icon."""
    header = bytearray(0x70)
    header[0x10:0x14] = b"NRO0"
    size = 0x70 + len(program)
    struct.pack_into("<I", header, 0x18, size)
    assets = b"ASET" + struct.pack("<IQQQQQQ", 0, 0x38, len(icon), 0x38 + len(icon), 0, 0, 0) + icon
    return bytes(header) + program + assets


class NroIconTest(unittest.TestCase):
    def test_committed_icon_is_what_the_switch_takes(self):
        self.assertEqual(nro_icon.check_structure(ICON, "switch/icon.jpg"), [])
        self.assertEqual(ICON[:3], b"\xff\xd8\xff")

    def test_committed_icon_is_the_masters_picture(self):
        try:
            import PIL  # noqa: F401
        except ImportError:
            self.skipTest("Pillow is not installed")
        self.assertEqual(nro_icon.check_icon(), [])

    def test_structure_refuses_the_wrong_icons(self):
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("Pillow is not installed")

        def jpeg(size=(256, 256), **options):
            out = io.BytesIO()
            Image.new("RGB", size, (90, 70, 160)).save(out, "JPEG", **options)
            return out.getvalue()

        self.assertEqual(nro_icon.check_structure(jpeg(subsampling=0), "x"), [])
        self.assertTrue(nro_icon.check_structure(jpeg((512, 512), subsampling=0), "x"))
        self.assertTrue(nro_icon.check_structure(jpeg(progressive=True, subsampling=0), "x"))
        self.assertTrue(nro_icon.check_structure(jpeg(subsampling=0, exif=Image.Exif().tobytes() + b"Exif\0\0" * 4), "x"))
        self.assertTrue(nro_icon.check_structure(jpeg(subsampling=2), "x"))
        self.assertTrue(nro_icon.check_structure(b"\x89PNG\r\n\x1a\n", "x"))

    def test_icon_is_found_where_elf2nro_puts_it(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "aw-nx.nro")
            Path(path).write_bytes(nro(ICON))
            self.assertEqual(nro_icon.nro_icon(path), ICON)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(nro_icon.check_nros([path]), [])

    def test_another_icon_is_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "aw.nro")
            Path(path).write_bytes(nro(b"\xff\xd8" + b"not the project's icon" + b"\xff\xd9"))
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(len(nro_icon.check_nros([path])), 1)

    def test_nro_without_assets_is_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "aw.nro")
            Path(path).write_bytes(nro(ICON)[:0x70 + 0x200])
            with self.assertRaises(ValueError):
                nro_icon.nro_icon(path)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(len(nro_icon.check_nros([path])), 1)


if __name__ == "__main__":
    unittest.main()
