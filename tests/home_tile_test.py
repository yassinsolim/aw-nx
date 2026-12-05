"""The HOME tile's package (switch/home_tile.py): the title id's checks, the control data and program NPDM it
writes, the files the tile starts from, and that no key is ever read into what it makes.

Runs on any machine with Python. One more check runs where hacBrewPack and `cryptography` are there
(HACBREWPACK=<the built hacbrewpack> ): it packs an NSP with throw-away keys it invents and reads it back."""
import hashlib
import importlib.util
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
spec = importlib.util.spec_from_file_location("home_tile", ROOT / "switch/home_tile.py")
home_tile = importlib.util.module_from_spec(spec)
spec.loader.exec_module(home_tile)

ICON = (ROOT / "switch/icon.jpg").read_bytes()
TILE_ID = home_tile.read_tile_id()


def nacp(startup_user=1, video_capture=0, saves=True):
    """A NACP as devkitPro's nacptool writes one for the launcher: a name in the first languages only."""
    data = bytearray(home_tile.NACP_SIZE)
    for language in range(16):
        name = b"Call of Duty: Advanced Warfare" if language < 2 else b"Unknown Application"
        data[language * 0x300:language * 0x300 + len(name)] = name
        data[language * 0x300 + 0x200:language * 0x300 + 0x205] = b"aw-nx"
    data[home_tile.NACP_VERSION:home_tile.NACP_VERSION + 5] = b"0.3.1"
    data[home_tile.NACP_STARTUP_USER] = startup_user
    data[home_tile.NACP_VIDEO_CAPTURE] = video_capture
    if saves:
        for offset in home_tile.NACP_SAVE_SIZES:
            struct.pack_into("<Q", data, offset, 0x4000000)
        struct.pack_into("<H", data, home_tile.NACP_CACHE_INDEX, 7)
    return bytes(data)


def nro(icon=ICON, control=None, program=b"\0" * 0x200):
    """An NRO as elf2nro writes it: the program, then 'ASET' with the icon and the NACP."""
    control = nacp() if control is None else control
    header = bytearray(0x70)
    header[0x10:0x14] = b"NRO0"
    struct.pack_into("<I", header, 0x18, 0x70 + len(program))
    assets = b"ASET" + struct.pack("<IQQQQQQ", 0, 0x38, len(icon), 0x38 + len(icon), len(control), 0, 0) + icon + control
    return bytes(header) + program + assets


def npdm(program_id=0x010E3D7237302000):
    """A main.npdm with the three places that name the program: META's offsets, ACI0 and ACID."""
    data = bytearray(0x600)
    data[0:4] = b"META"
    struct.pack_into("<4I", data, 0x70, 0x340, 0xB8, 0x80, 0x2B8)
    data[0x340:0x344] = b"ACI0"
    struct.pack_into("<Q", data, 0x340 + 0x10, program_id)
    data[0x80 + 0x200:0x80 + 0x204] = b"ACID"
    struct.pack_into("<QQ", data, 0x80 + 0x210, program_id, program_id)
    return bytes(data)


class Staged:
    def __init__(self, test, control=None, video_capture=2, icon=ICON):
        self.dir = tempfile.TemporaryDirectory()
        test.addCleanup(self.dir.cleanup)
        base = Path(self.dir.name)
        (base / "stub").mkdir()
        (base / "stub/main").write_bytes(b"NSO0" + bytes(0x100))
        (base / "stub/main.npdm").write_bytes(npdm())
        (base / "aw-nx.nro").write_bytes(nro(icon=icon, control=control))
        self.out = base / "out"
        self.out.mkdir()
        self.facts = home_tile.stage(str(base / "aw-nx.nro"), str(base / "stub"), str(self.out), TILE_ID, video_capture)

    def read(self, *parts):
        return (self.out.joinpath(*parts)).read_bytes()


class TitleId(unittest.TestCase):
    def test_the_committed_id_is_one_a_forwarder_may_have(self):
        self.assertEqual(home_tile.id_problems(TILE_ID), [])
        self.assertEqual(TILE_ID >> 56, 0x05, "05 is the forwarders' prefix; retail software is 01")
        self.assertEqual(TILE_ID & 0xFFF, 0, "an application's id is a multiple of 0x1000")

    def test_it_is_not_the_id_sphaira_would_give_this_launcher_or_the_other_port(self):
        for path in ("/switch/aw-nx/aw-nx.nro", "sdmc:/switch/aw-nx/aw-nx.nro",
                     "/switch/aw-rebase/aw-rebase.nro", "sdmc:/switch/aw-rebase/aw-rebase.nro"):
            self.assertNotEqual(TILE_ID, home_tile.sphaira_id(path), path)

    def test_bad_ids_are_refused(self):
        for bad in (0x0100000000001000, 0x0541574E58000001, 0x0041574E58000000, home_tile.sphaira_id("/switch/aw-nx/aw-nx.nro")):
            self.assertTrue(home_tile.id_problems(bad), "%016X" % bad)
        with self.assertRaises(home_tile.TileError):
            home_tile.parse_id("0541574E5800000")

    def test_the_launcher_reads_the_same_file(self):
        cmake = (ROOT / "switch/launcher/CMakeLists.txt").read_text()
        self.assertIn("../TILE_ID", cmake)
        self.assertIn("AW_NX_TILE_ID=0x${AW_NX_TILE_ID}ULL", cmake)
        self.assertEqual((ROOT / "switch/TILE_ID").read_text().strip(), "%016X" % TILE_ID)


class ControlData(unittest.TestCase):
    def test_every_language_has_the_launchers_name_author_and_version(self):
        facts = home_tile.nacp_facts(home_tile.patch_nacp(nacp(), TILE_ID, 2))
        self.assertEqual(facts["names"], {"Call of Duty: Advanced Warfare"})
        self.assertEqual(facts["authors"], {"aw-nx"})
        self.assertEqual(facts["version"], "0.3.1")

    def test_ids_profile_screenshots_and_saves(self):
        patched = home_tile.patch_nacp(nacp(startup_user=1), TILE_ID, 2)
        facts = home_tile.nacp_facts(patched)
        self.assertEqual((facts["presence_group"], facts["save_owner"]), (TILE_ID, TILE_ID))
        self.assertEqual(facts["add_on_base"], TILE_ID + 0x1000)
        self.assertEqual((facts["startup_user"], facts["screenshot"], facts["video_capture"]), (0, 0, 2))
        self.assertEqual(facts["save_bytes"], 0)
        self.assertEqual(struct.unpack_from("<H", patched, home_tile.NACP_CACHE_INDEX)[0], 0)

    def test_video_capture_is_a_choice(self):
        for value in (0, 1, 2):
            self.assertEqual(home_tile.nacp_facts(home_tile.patch_nacp(nacp(), TILE_ID, value))["video_capture"], value)
        with self.assertRaises(home_tile.TileError):
            home_tile.patch_nacp(nacp(), TILE_ID, 3)

    def test_only_the_named_fields_change(self):
        before, after = nacp(), home_tile.patch_nacp(nacp(), TILE_ID, 2)
        names = range(0, 16 * 0x300)
        fields = {home_tile.NACP_STARTUP_USER, home_tile.NACP_STARTUP_OPTION, home_tile.NACP_SCREENSHOT,
                  home_tile.NACP_VIDEO_CAPTURE, home_tile.NACP_CACHE_INDEX, home_tile.NACP_CACHE_INDEX + 1}
        for first, width in [(home_tile.NACP_PRESENCE_GROUP, 8), (home_tile.NACP_ADD_ON_BASE, 8),
                             (home_tile.NACP_SAVE_OWNER, 8), (home_tile.NACP_PSEUDO_SEED, 8),
                             (home_tile.NACP_LOCAL_COMM, 64)] + [(o, 8) for o in home_tile.NACP_SAVE_SIZES]:
            fields.update(range(first, first + width))
        changed = {i for i in range(len(before)) if before[i] != after[i]}
        self.assertTrue(changed - set(names) <= fields, sorted(hex(i) for i in changed - set(names) - fields))

    def test_a_nacp_without_a_name_is_refused(self):
        with self.assertRaises(home_tile.TileError):
            home_tile.patch_nacp(bytes(home_tile.NACP_SIZE), TILE_ID, 2)


class Npdm(unittest.TestCase):
    def test_the_program_id_and_its_range_are_the_tiles(self):
        patched = home_tile.patch_npdm(npdm(), TILE_ID)
        self.assertEqual(home_tile.npdm_facts(patched), (TILE_ID, TILE_ID, TILE_ID))
        self.assertEqual(len(patched), len(npdm()))

    def test_a_file_that_is_not_an_npdm_is_refused(self):
        with self.assertRaises(home_tile.TileError):
            home_tile.patch_npdm(b"\0" * 0x600, TILE_ID)


class Stage(unittest.TestCase):
    def test_the_files_hacbrewpack_packs(self):
        staged = Staged(self)
        self.assertEqual(staged.facts["problems"], [])
        self.assertEqual(sorted(p.name for p in staged.out.iterdir()), ["control", "exefs", "romfs"])
        self.assertEqual(staged.read("exefs/main")[:4], b"NSO0")
        self.assertEqual(sorted(p.name for p in (staged.out / "romfs").iterdir()), ["nextArgv", "nextNroPath"])
        self.assertEqual(staged.read("romfs/nextNroPath"), b"sdmc:/switch/aw-nx/aw-nx.nro")
        self.assertEqual(staged.read("romfs/nextArgv"), b"sdmc:/switch/aw-nx/aw-nx.nro")

    def test_the_tile_starts_the_launcher_the_setup_puts_on_the_card(self):
        # sdmc:/switch/aw-nx/aw-nx.nro is where switch/setup.sh copies it and where the README says it lives.
        self.assertIn('"$SD/switch/aw-nx/aw-nx.nro"', (ROOT / "switch/setup.sh").read_text())
        self.assertEqual(home_tile.NRO_PATH, "sdmc:/switch/aw-nx/aw-nx.nro")

    def test_another_nro_may_be_started_and_only_a_path_on_the_card(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            (base / "stub").mkdir()
            (base / "stub/main").write_bytes(b"NSO0" + bytes(0x100))
            (base / "stub/main.npdm").write_bytes(npdm())
            (base / "aw-nx.nro").write_bytes(nro())
            args = (str(base / "aw-nx.nro"), str(base / "stub"), str(base / "out"), TILE_ID, 2)
            facts = home_tile.stage(*args, "sdmc:/aw-nx/bin/aw-nx_test.nro")
            self.assertEqual(facts["nro_path"], "sdmc:/aw-nx/bin/aw-nx_test.nro")
            for bad in ("/switch/aw-nx/aw-nx.nro", "sdmc:/x.txt", "sdmc:/" + "a" * 600 + ".nro", "sdmc:/caf\u00e9.nro"):
                with self.assertRaises(home_tile.TileError, msg=bad):
                    home_tile.stage(*args, bad)

    def test_every_language_has_the_launchers_icon_and_nothing_else(self):
        staged = Staged(self)
        icons = sorted(p.name for p in (staged.out / "control").glob("icon_*.dat"))
        self.assertEqual(icons, sorted("icon_%s.dat" % language for language in home_tile.LANGUAGES))
        for name in icons:
            self.assertEqual(staged.read("control", name), ICON)
        self.assertEqual(sorted(p.name for p in (staged.out / "control").iterdir()), sorted(icons + ["control.nacp"]))

    def test_facts_are_read_back_from_the_files(self):
        staged = Staged(self)
        self.assertEqual(staged.facts["tile_id"], TILE_ID)
        self.assertEqual(staged.facts["npdm_program"], TILE_ID)
        self.assertEqual(staged.facts["icon_sha256"], hashlib.sha256(ICON).hexdigest())
        self.assertEqual(staged.facts["video_capture"], 2)

    def test_an_icon_the_switch_would_show_as_a_question_mark_is_refused(self):
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("Pillow is not installed")
        import io
        out = io.BytesIO()
        Image.new("RGB", (64, 64)).save(out, "JPEG")
        with self.assertRaises(home_tile.TileError):
            Staged(self, icon=out.getvalue())

    def test_a_stub_that_is_not_an_nso_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            (base / "stub").mkdir()
            (base / "stub/main").write_bytes(b"ELF\0")
            (base / "stub/main.npdm").write_bytes(npdm())
            (base / "aw-nx.nro").write_bytes(nro())
            with self.assertRaises(home_tile.TileError):
                home_tile.stage(str(base / "aw-nx.nro"), str(base / "stub"), str(base / "out"), TILE_ID)


class Keys(unittest.TestCase):
    NAMES = "header_key = %s\nkey_area_key_application_00 = %s\n"

    def test_key_names_returns_names_and_no_values(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "prod.keys"
            secret = "ab" * 32
            path.write_text(self.NAMES % (secret, "cd" * 16))
            names = home_tile.key_names(str(path))
            self.assertEqual(names, {"header_key", "key_area_key_application_00"})
            self.assertNotIn(secret, " ".join(names))

    def test_a_key_file_without_the_two_keys_is_refused_and_a_missing_one_too(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "prod.keys"
            path.write_text("master_key_00 = " + "00" * 16 + "\n")
            with self.assertRaises(home_tile.TileError):
                home_tile.check_keys(str(path))
            with self.assertRaises(home_tile.TileError):
                home_tile.check_keys(str(Path(tmp) / "none.keys"))
            path.write_text(self.NAMES % ("11" * 32, "22" * 16))
            home_tile.check_keys(str(path))

    def test_nothing_staged_holds_a_key(self):
        staged = Staged(self)
        header, area = os.urandom(32), os.urandom(16)
        for path in staged.out.rglob("*"):
            if path.is_file():
                data = path.read_bytes()
                self.assertNotIn(header, data)
                self.assertNotIn(area, data)
        # And the source takes keys only as a file for hacBrewPack, never copying one.
        source = (ROOT / "switch/home_tile.py").read_text()
        self.assertNotIn("shutil.copy(keys", source)
        self.assertIn('"-k", os.path.abspath(keys)', source)

    def test_the_repository_cannot_take_a_key_or_a_package(self):
        sys.path.insert(0, str(ROOT / "tools"))
        import check_no_game_files as guard
        for name in ("prod.keys", "x/title.keys", "keys.dat", "out/aw-nx-home-tile [0541574E58000000].nsp", "a.nca"):
            self.assertTrue(guard.violations([name], lambda p: b"", lambda p: 10), name)


@unittest.skipUnless(os.environ.get("HACBREWPACK"), "HACBREWPACK=<hacbrewpack> to pack a test NSP")
class Packed(unittest.TestCase):
    def test_an_nsp_made_with_throw_away_keys_reads_back_as_staged(self):
        try:
            import cryptography  # noqa: F401
        except ImportError:
            self.skipTest("cryptography is not installed")
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            (base / "stub").mkdir()
            (base / "stub/main").write_bytes(b"NSO0" + bytes(0x100))
            (base / "stub/main.npdm").write_bytes(npdm())
            (base / "aw-nx.nro").write_bytes(nro())
            keys = base / "throwaway.keys"
            header_key, area_key = os.urandom(32), os.urandom(16)
            keys.write_text("header_key = %s\nkey_area_key_application_00 = %s\n" % (header_key.hex(), area_key.hex()))
            facts = home_tile.build(str(base / "aw-nx.nro"), str(base / "stub"), os.environ["HACBREWPACK"], str(keys),
                                    str(base / "out"), TILE_ID)
            nsp = Path(facts["nsp"]).read_bytes()
            self.assertNotIn(header_key, nsp)
            self.assertNotIn(area_key, nsp)
            self.assertNotIn(header_key.hex().encode(), nsp)
            read = home_tile.inspect(facts["nsp"], str(keys))
            self.assertEqual({program for _name, _kind, program in read["ncas"]}, {TILE_ID})
            self.assertEqual(sorted(kind for _name, kind, _program in read["ncas"]), [0, 1, 2])
            self.assertEqual(read["npdm"], (TILE_ID, TILE_ID, TILE_ID))
            self.assertEqual(read["nro_path"], home_tile.NRO_PATH)
            self.assertEqual(read["nacp"]["name"], "Call of Duty: Advanced Warfare")
            self.assertEqual(read["icon_sha256"], {hashlib.sha256(ICON).hexdigest()})


if __name__ == "__main__":
    unittest.main()
