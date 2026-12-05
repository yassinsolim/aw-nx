#!/usr/bin/env python3
"""The Advanced Warfare tile on the Switch's HOME menu: the package that makes it, from your own files.

A HOME tile is a small installed title (a "forwarder") whose program is nx-hbloader's forwarder build:
started from HOME it loads sdmc:/switch/aw-nx/aw-nx.nro, the launcher, as an application, with the
console's full memory, and no Homebrew Menu and no R held. This tool stages that title's files and,
with your own console's keys, has hacBrewPack pack them into an NSP you install on the console.

    home_tile.py stage   --nro aw-nx.nro --stub <dir> --out <dir>            no keys: the files, and what they say
    home_tile.py build   --nro aw-nx.nro --stub <dir> --hacbrewpack <exe> --keys prod.keys --out <dir>
    home_tile.py inspect <file.nsp> --keys prod.keys                         what an NSP says (needs `cryptography`)
    home_tile.py id                                                          the tile's title id and its checks

What comes from where (switch/home_tile.sh gets the two tools, pinned):
  * the name, author, version, icon and the rest of the control data: the launcher's own NRO (its
    NACP and icon, the project's own: switch/icon.jpg), patched for a title (below);
  * the program: the stub, nx-hbloader's forwarder build (ISC licence), `main` and `main.npdm`, which
    this tool gives the tile's title id (switch/TILE_ID) in the program's NPDM;
  * the keys: the player's own prod.keys (Lockpick_RCM dumps it from the console), read by hacBrewPack
    alone. This tool looks only that `header_key` and `key_area_key_application_00` are named in it; it
    never prints, copies or stores a key, and nothing it writes holds one. The NSP is made with the
    Switch's published format and keys, and carries no Nintendo logo (`--nologo`), game art or game text.

Standard library only; `inspect` also wants `cryptography` (pip install cryptography).
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
TILE_ID_FILE = os.path.join(ROOT, "switch", "TILE_ID")
NRO_PATH = "sdmc:/switch/aw-nx/aw-nx.nro"
LANGUAGES = ["AmericanEnglish", "BritishEnglish", "Japanese", "French", "German", "LatinAmericanSpanish",
             "Spanish", "Italian", "Dutch", "CanadianFrench", "Portuguese", "Russian", "Korean",
             "TraditionalChinese", "SimplifiedChinese", "BrazilianPortuguese"]
NACP_SIZE = 0x4000
TITLE_SIZE = 0x300        # a language's entry: name 0x200, author 0x100
# The NACP's fields (libnx's NacpStruct; the same offsets NTON and sphaira patch).
NACP_STARTUP_USER = 0x3025
NACP_SCREENSHOT = 0x3034
NACP_VIDEO_CAPTURE = 0x3035
NACP_PRESENCE_GROUP = 0x3038
NACP_VERSION = 0x3060
NACP_ADD_ON_BASE = 0x3070
NACP_SAVE_OWNER = 0x3078
NACP_SAVE_SIZES = (0x3080, 0x3088, 0x3090, 0x3098, 0x30A0, 0x3148, 0x3150, 0x3158, 0x3160, 0x3168, 0x3170,
                   0x3178, 0x3180)
NACP_LOCAL_COMM = 0x30B0   # eight ids
NACP_PSEUDO_SEED = 0x30F8
NACP_STARTUP_OPTION = 0x3141
NACP_CACHE_INDEX = 0x3188
VIDEO_CAPTURE_WORDS = {0: "disabled", 1: "manual", 2: "enabled"}
KEYS_NEEDED = ("header_key", "key_area_key_application_00")


class TileError(Exception):
    pass


# ---- the title id -----------------------------------------------------------------------------

def read_tile_id(path=TILE_ID_FILE):
    with open(path, encoding="ascii") as f:
        return parse_id(f.read().strip())


def parse_id(text):
    if not re.fullmatch(r"[0-9A-Fa-f]{16}", text):
        raise TileError(f"title id {text!r}: sixteen hexadecimal digits are wanted")
    return int(text, 16)


def sphaira_id(path):
    """The id sphaira's Install Forwarder gives an NRO at `path`: 05 and 52 bits of the SHA-256 of the
    path written twice (owo.cpp: tid = 0x05... | hash & 0x00FFFFFFFFFFF000 over nro_path + args)."""
    digest = hashlib.sha256((path + path).encode()).digest()
    return 0x0500000000000000 | (struct.unpack("<Q", digest[:8])[0] & 0x00FFFFFFFFFFF000)


def id_problems(tile_id):
    """Reasons this is not a title id for a forwarder; empty when it is one."""
    problems = []
    if tile_id >> 56 != 0x05:
        problems.append("the top byte is not 05: forwarders use 05, retail software 01 (0100...), "
                        "and Atmosphere's modules 00FF, 41, 42, 43 and 69")
    if tile_id & 0xFFF:
        problems.append("the low twelve bits are not zero: an application's id is a multiple of 0x1000 "
                        "(+0x800 is its update, +0x1000 and up its add-on content)")
    for path in ("/switch/aw-nx/aw-nx.nro", "sdmc:/switch/aw-nx/aw-nx.nro"):
        if tile_id == sphaira_id(path):
            problems.append(f"sphaira's own id for {path}: the two tiles would replace each other")
    return problems


# ---- an NRO's assets ---------------------------------------------------------------------------

def nro_assets(data, what="the NRO"):
    """(icon, nacp) bytes of an NRO's asset section (the 'ASET' after the program)."""
    if data[0x10:0x14] != b"NRO0":
        raise TileError(f"{what} is not an NRO (no NRO0 at 0x10)")
    program_size = struct.unpack_from("<I", data, 0x18)[0]
    if data[program_size:program_size + 4] != b"ASET":
        raise TileError(f"{what} has no asset section: libnx's elf2nro adds one only with --icon and --nacp")
    version, icon_off, icon_size, nacp_off, nacp_size = struct.unpack_from("<IQQQQ", data, program_size + 4)
    for name, off, size in (("icon", icon_off, icon_size), ("NACP", nacp_off, nacp_size)):
        if size == 0 or program_size + off + size > len(data):
            raise TileError(f"{what}: the asset section's {name} is empty or runs past the end of the file")
    if nacp_size != NACP_SIZE:
        raise TileError(f"{what}: the NACP is {nacp_size} bytes, not {NACP_SIZE}")
    return (data[program_size + icon_off:program_size + icon_off + icon_size],
            data[program_size + nacp_off:program_size + nacp_off + nacp_size])


def text_at(nacp, offset, size):
    return nacp[offset:offset + size].split(b"\0", 1)[0].decode("utf-8", "replace")


def nacp_facts(nacp):
    names = {text_at(nacp, i * TITLE_SIZE, 0x200) for i in range(16)}
    authors = {text_at(nacp, i * TITLE_SIZE + 0x200, 0x100) for i in range(16)}
    return {
        "names": names, "authors": authors,
        "name": text_at(nacp, 0, 0x200), "author": text_at(nacp, 0x200, 0x100),
        "version": text_at(nacp, NACP_VERSION, 0x10),
        "video_capture": nacp[NACP_VIDEO_CAPTURE], "screenshot": nacp[NACP_SCREENSHOT],
        "startup_user": nacp[NACP_STARTUP_USER],
        "presence_group": struct.unpack_from("<Q", nacp, NACP_PRESENCE_GROUP)[0],
        "save_owner": struct.unpack_from("<Q", nacp, NACP_SAVE_OWNER)[0],
        "add_on_base": struct.unpack_from("<Q", nacp, NACP_ADD_ON_BASE)[0],
        "save_bytes": sum(struct.unpack_from("<Q", nacp, o)[0] for o in NACP_SAVE_SIZES),
    }


def patch_nacp(nacp, tile_id, video_capture):
    """The launcher's NACP as the tile's control data: the same name, author and version in every
    language, the title's ids, no profile choice, screenshots on, no save data."""
    if len(nacp) != NACP_SIZE:
        raise TileError(f"a NACP is {NACP_SIZE} bytes, this one {len(nacp)}")
    if video_capture not in VIDEO_CAPTURE_WORDS:
        raise TileError("video capture is 0 (disabled), 1 (manual) or 2 (enabled)")
    out = bytearray(nacp)
    name, author = out[0:0x200], out[0x200:0x300]
    if not text_at(out, 0, 0x200) or not text_at(out, 0x200, 0x100):
        raise TileError("the NRO's NACP has no name or author in AmericanEnglish")
    for language in range(16):
        out[language * TITLE_SIZE:language * TITLE_SIZE + 0x200] = name
        out[language * TITLE_SIZE + 0x200:(language + 1) * TITLE_SIZE] = author
    out[NACP_STARTUP_USER] = 0
    out[NACP_STARTUP_OPTION] = 0
    out[NACP_SCREENSHOT] = 0            # allowed
    out[NACP_VIDEO_CAPTURE] = video_capture
    for offset in NACP_SAVE_SIZES:
        out[offset:offset + 8] = bytes(8)
    out[NACP_CACHE_INDEX:NACP_CACHE_INDEX + 2] = bytes(2)
    struct.pack_into("<Q", out, NACP_PRESENCE_GROUP, tile_id)
    struct.pack_into("<Q", out, NACP_SAVE_OWNER, tile_id)
    struct.pack_into("<Q", out, NACP_ADD_ON_BASE, tile_id + 0x1000)
    struct.pack_into("<Q", out, NACP_PSEUDO_SEED, tile_id)
    for slot in range(8):
        struct.pack_into("<Q", out, NACP_LOCAL_COMM + 8 * slot, tile_id)
    return bytes(out)


# ---- the program's NPDM --------------------------------------------------------------------------

def npdm_facts(npdm):
    """(aci0 program id, acid min, acid max, highest cpu id, lowest cpu id) of a main.npdm."""
    if npdm[:4] != b"META":
        raise TileError("main.npdm has no META header")
    aci0, _aci0_size, acid, _acid_size = struct.unpack_from("<4I", npdm, 0x70)
    if npdm[aci0:aci0 + 4] != b"ACI0" or npdm[acid + 0x200:acid + 0x204] != b"ACID":
        raise TileError("main.npdm: no ACI0 / ACID where the META header says")
    program = struct.unpack_from("<Q", npdm, aci0 + 0x10)[0]
    low, high = struct.unpack_from("<QQ", npdm, acid + 0x210)
    return program, low, high


def patch_npdm(npdm, tile_id):
    out = bytearray(npdm)
    npdm_facts(out)
    aci0, _a, acid, _b = struct.unpack_from("<4I", out, 0x70)
    struct.pack_into("<Q", out, aci0 + 0x10, tile_id)
    struct.pack_into("<QQ", out, acid + 0x210, tile_id, tile_id)
    return bytes(out)


# ---- staging ---------------------------------------------------------------------------------

def stage(nro_file, stub_dir, out_dir, tile_id, video_capture=2, nro_path=NRO_PATH):
    """Writes hacBrewPack's tree under out_dir (exefs/ romfs/ control/); returns what it says."""
    if not re.fullmatch(r"sdmc:/[ -~]{1,480}\.nro", nro_path):
        raise TileError(f"{nro_path!r}: the tile starts an NRO on the SD card, named as sdmc:/<path>.nro in plain ASCII")
    problems = id_problems(tile_id)
    if problems:
        raise TileError("title id %016X: %s" % (tile_id, "; ".join(problems)))
    with open(nro_file, "rb") as f:
        icon, nacp = nro_assets(f.read(), nro_file)
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import nro_icon
    bad = nro_icon.check_structure(icon, "the NRO's icon")
    if bad:
        raise TileError("; ".join(bad))
    patched = patch_nacp(nacp, tile_id, video_capture)
    for name in ("main", "main.npdm"):
        if not os.path.isfile(os.path.join(stub_dir, name)):
            raise TileError(f"{stub_dir}/{name} is missing: the forwarder stub is `main` and `main.npdm`")
    with open(os.path.join(stub_dir, "main"), "rb") as f:
        main = f.read()
    with open(os.path.join(stub_dir, "main.npdm"), "rb") as f:
        npdm = patch_npdm(f.read(), tile_id)
    if main[:4] != b"NSO0":
        raise TileError(f"{stub_dir}/main is not an NSO")

    for sub in ("exefs", "romfs", "control"):
        shutil.rmtree(os.path.join(out_dir, sub), ignore_errors=True)
        os.makedirs(os.path.join(out_dir, sub))
    with open(os.path.join(out_dir, "exefs", "main"), "wb") as f:
        f.write(main)
    with open(os.path.join(out_dir, "exefs", "main.npdm"), "wb") as f:
        f.write(npdm)
    # nx-hbloader's forwarder reads these two files from the program's RomFS: the NRO to load and its argv
    # (argv[0], as the Homebrew Menu gives it).
    with open(os.path.join(out_dir, "romfs", "nextNroPath"), "wb") as f:
        f.write(nro_path.encode("ascii"))
    with open(os.path.join(out_dir, "romfs", "nextArgv"), "wb") as f:
        f.write(nro_path.encode("ascii"))
    with open(os.path.join(out_dir, "control", "control.nacp"), "wb") as f:
        f.write(patched)
    for language in LANGUAGES:
        with open(os.path.join(out_dir, "control", f"icon_{language}.dat"), "wb") as f:
            f.write(icon)
    return staged_facts(out_dir, tile_id)


def staged_facts(out_dir, tile_id):
    """What the staged tree says, read back from the files (not from what was meant to be written)."""
    def read(*parts):
        with open(os.path.join(out_dir, *parts), "rb") as f:
            return f.read()
    nacp = nacp_facts(read("control", "control.nacp"))
    program, low, high = npdm_facts(read("exefs", "main.npdm"))
    icons = {language: hashlib.sha256(read("control", f"icon_{language}.dat")).hexdigest()
             for language in LANGUAGES}
    problems = []
    if not (program == low == high == tile_id):
        problems.append("main.npdm: the program id (%016X) and the range (%016X-%016X) are not the tile's" %
                        (program, low, high))
    if len(nacp["names"]) != 1 or len(nacp["authors"]) != 1:
        problems.append("the NACP's name or author is not the same in every language")
    for field in ("presence_group", "save_owner"):
        if nacp[field] != tile_id:
            problems.append(f"the NACP's {field} is not the tile's id")
    if nacp["add_on_base"] != tile_id + 0x1000:
        problems.append("the NACP's add-on base id is not the tile's id + 0x1000")
    if nacp["save_bytes"]:
        problems.append("the NACP asks for save data")
    if len(set(icons.values())) != 1:
        problems.append("the icons differ between languages")
    return {
        "tile_id": tile_id, "name": nacp["name"], "author": nacp["author"], "version": nacp["version"],
        "video_capture": nacp["video_capture"], "screenshot": nacp["screenshot"],
        "startup_user": nacp["startup_user"], "npdm_program": program, "npdm_range": (low, high),
        "nro_path": read("romfs", "nextNroPath").decode("ascii"),
        "argv": read("romfs", "nextArgv").decode("ascii"),
        "icon_sha256": next(iter(icons.values())), "icon_bytes": len(read("control", "icon_AmericanEnglish.dat")),
        "main_sha256": hashlib.sha256(read("exefs", "main")).hexdigest(),
        "npdm_sha256": hashlib.sha256(read("exefs", "main.npdm")).hexdigest(),
        "problems": problems,
    }


def say_facts(facts, heading):
    print(heading)
    print("  title id        %016X" % facts["tile_id"])
    print(f"  name / author   {facts['name']} / {facts['author']}   version {facts['version']}")
    print(f"  starts          {facts['nro_path']}   (argv {facts['argv']})")
    print("  program NPDM    id %016X, range %016X-%016X" % ((facts["npdm_program"],) + tuple(facts["npdm_range"])))
    print(f"  video capture   {VIDEO_CAPTURE_WORDS[facts['video_capture']]} "
          f"(screenshots {'on' if facts['screenshot'] == 0 else 'off'}, profile choice "
          f"{'asked' if facts['startup_user'] else 'not asked'})")
    print(f"  icon            {facts['icon_bytes']} bytes JPEG, sha256 {facts['icon_sha256'][:16]}")
    print(f"  stub            main {facts['main_sha256'][:16]}, main.npdm {facts['npdm_sha256'][:16]}")
    for problem in facts["problems"]:
        print("  PROBLEM:", problem)


# ---- keys -------------------------------------------------------------------------------------

def key_names(path):
    """The key names a prod.keys file defines: names only, values are never read into a variable."""
    names = set()
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            head, sep, _ = line.partition("=")
            if sep:
                names.add(head.strip())
    return names


def check_keys(path):
    if not os.path.isfile(path):
        raise TileError(f"{path} is not there. It is your own console's key file (Lockpick_RCM writes "
                        "sdmc:/switch/prod.keys); this project never provides one.")
    missing = [name for name in KEYS_NEEDED if name not in key_names(path)]
    if missing:
        raise TileError(f"{path} does not name {', '.join(missing)}: dump the keys again with the "
                        "Lockpick_RCM that matches your firmware")


# ---- build ------------------------------------------------------------------------------------

def build(nro_file, stub_dir, hacbrewpack, keys, out_dir, tile_id, video_capture=2, plaintext=False,
          nro_path=NRO_PATH):
    check_keys(keys)
    exe = shutil.which(hacbrewpack) or hacbrewpack
    if not os.path.isfile(exe):
        raise TileError(f"hacbrewpack is not at {hacbrewpack}")
    os.makedirs(out_dir, exist_ok=True)
    work = tempfile.mkdtemp(prefix="aw-nx-tile-", dir=out_dir)
    try:
        facts = stage(nro_file, stub_dir, work, tile_id, video_capture, nro_path)
        say_facts(facts, "the tile's files:")
        if facts["problems"]:
            raise TileError("the staged files are wrong; not packing them")
        command = [exe, "-k", os.path.abspath(keys), "--titleid", "%016X" % tile_id, "--nologo",
                   "--nspdir", os.path.join(work, "nsp"), "--ncadir", os.path.join(work, "nca"),
                   "--tempdir", os.path.join(work, "temp"), "--backupdir", os.path.join(work, "backup")]
        if plaintext:
            command.append("--plaintext")
        run = subprocess.run(command, cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        log = run.stdout.decode("utf-8", "replace")
        if run.returncode:
            raise TileError(f"hacBrewPack failed ({run.returncode}):\n{log}")
        # hacBrewPack writes the id in lower case; a case-sensitive disk keeps it so.
        nsp_dir = os.path.join(work, "nsp")
        found = [n for n in os.listdir(nsp_dir) if n.lower() == "%016x.nsp" % tile_id] if os.path.isdir(nsp_dir) else []
        if len(found) != 1:
            raise TileError(f"hacBrewPack made no {'%016x.nsp' % tile_id} in its output folder:\n{log}")
        made = os.path.join(nsp_dir, found[0])
        target = os.path.join(out_dir, "aw-nx-home-tile [%016X].nsp" % tile_id)
        shutil.move(made, target)
        facts["nsp"] = target
        return facts
    finally:
        shutil.rmtree(work, ignore_errors=True)


# ---- reading an NSP back ---------------------------------------------------------------------------

def pfs0_files(data, base=0):
    """{name: (offset, size)} of a PFS0 that starts at data[base:]."""
    if data[base:base + 4] != b"PFS0":
        raise TileError("not a PFS0")
    count, strings = struct.unpack_from("<II", data, base + 4)
    table = base + 0x10 + 0x18 * count
    start = table + strings
    files = {}
    for i in range(count):
        offset, size, name_at = struct.unpack_from("<QQI", data, base + 0x10 + 0x18 * i)
        name = data[table + name_at:data.index(b"\0", table + name_at)].decode()
        files[name] = (start + offset, size)
    return files


def parse_keys(path, names):
    found = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            head, sep, tail = line.partition("=")
            if sep and head.strip() in names:
                found[head.strip()] = bytes.fromhex(tail.strip())
    missing = [n for n in names if n not in found]
    if missing:
        raise TileError(f"{path} does not name {', '.join(missing)}")
    return found


def aes(key, mode):
    try:
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    except ImportError:
        raise TileError("inspect needs the `cryptography` package (pip install cryptography)")
    return Cipher(algorithms.AES(key), mode)


def nca_open(blob, header_key, kaek):
    """(header fields, sections) of one NCA: the header decrypted, each section's bytes decrypted."""
    try:
        from cryptography.hazmat.primitives.ciphers import modes
    except ImportError:
        raise TileError("inspect needs the `cryptography` package (pip install cryptography)")
    header = b""
    for sector in range(0xC00 // 0x200):
        # Nintendo's XTS counts the sector as a big-endian number
        tweak = sector.to_bytes(16, "big")
        header += aes(header_key, modes.XTS(tweak)).decryptor().update(blob[sector * 0x200:(sector + 1) * 0x200])
    if header[0x200:0x204] != b"NCA3":
        raise TileError("an NCA's header does not decrypt to NCA3: the keys are not the ones it was made with")
    content_type = header[0x205]
    crypto = max(header[0x206], header[0x220])
    crypto = crypto - 1 if crypto else 0
    program_id = struct.unpack_from("<Q", header, 0x210)[0]
    sections = []
    for index in range(4):
        start, end = struct.unpack_from("<II", header, 0x240 + 0x10 * index)
        if end == 0:
            continue
        fs = header[0x400 + 0x200 * index:0x600 + 0x200 * index]
        partition, hash_type, crypt = fs[2], fs[3], fs[4]
        first, last = start * 0x200, end * 0x200
        raw = blob[first:last]
        if crypt == 3:
            key_area = header[0x300:0x340]
            if crypto not in kaek:
                raise TileError(f"an NCA is encrypted for master key {crypto}: only key_area_key_application_00 is read")
            ctr_key = aes(kaek[crypto], modes.ECB()).decryptor().update(key_area[0x20:0x30])
            counter = fs[0x140:0x148][::-1] + (first >> 4).to_bytes(8, "big")
            raw = aes(ctr_key, modes.CTR(counter)).decryptor().update(raw)
        elif crypt != 1:
            raise TileError(f"section {index}: encryption type {crypt} is not one a forwarder has")
        sections.append({"partition": partition, "hash": hash_type, "data": raw, "fs": fs})
    return {"type": content_type, "program_id": program_id}, sections


def section_pfs0(section):
    fs, data = section["fs"], section["data"]
    pfs0_off = struct.unpack_from("<Q", fs, 8 + 0x20 + 8 + 16)[0]
    return pfs0_files(data, pfs0_off), pfs0_off


def section_romfs(section):
    """{name: bytes} of the root of a RomFS section (IVFC)."""
    fs, data = section["fs"], section["data"]
    if fs[8:12] != b"IVFC":
        raise TileError("a RomFS section without IVFC")
    levels = struct.unpack_from("<I", fs, 8 + 0xC)[0]
    base = 8 + 0x10
    last = base + 0x18 * (levels - 2)      # `levels` counts the master hash too: the data is the last real level
    offset = struct.unpack_from("<Q", fs, last)[0]
    header = struct.unpack_from("<10Q", data, offset)
    file_meta_off, file_meta_size, data_off = header[7], header[8], header[9]
    files, at = {}, offset + file_meta_off
    end = at + file_meta_size
    while at < end:
        file_offset, size = struct.unpack_from("<QQ", data, at + 8)
        name_len = struct.unpack_from("<I", data, at + 0x1C)[0]
        name = data[at + 0x20:at + 0x20 + name_len].decode()
        start = offset + data_off + file_offset
        files[name] = data[start:start + size]
        at += 0x20 + ((name_len + 3) & ~3)
    return files


def inspect(nsp_file, keys):
    with open(nsp_file, "rb") as f:
        blob = f.read()
    secret = parse_keys(keys, ("header_key", "key_area_key_application_00"))
    header_key, kaek = secret["header_key"], {0: secret["key_area_key_application_00"]}
    entries = pfs0_files(blob)
    facts = {"files": sorted(entries), "ncas": []}
    for name, (offset, size) in sorted(entries.items()):
        if not name.endswith(".nca"):
            continue
        info, sections = nca_open(blob[offset:offset + size], header_key, kaek)
        facts["ncas"].append((name, info["type"], info["program_id"]))
        for section in sections:
            if section["partition"] == 1:
                files, _ = section_pfs0(section)
                data = section["data"]
                if "main.npdm" in files:
                    start, length = files["main.npdm"]
                    facts["npdm"] = npdm_facts(data[start:start + length])
                    start, length = files["main"]
                    facts["main_sha256"] = hashlib.sha256(data[start:start + length]).hexdigest()
            elif section["partition"] == 0:
                romfs = section_romfs(section)
                if "control.nacp" in romfs:
                    facts["nacp"] = nacp_facts(romfs["control.nacp"])
                    facts["icons"] = sorted(n for n in romfs if n.startswith("icon_"))
                    facts["icon_sha256"] = {hashlib.sha256(romfs[n]).hexdigest() for n in facts["icons"]}
                    facts["nacp_bytes"] = romfs["control.nacp"]
                if "nextNroPath" in romfs:
                    facts["nro_path"] = romfs["nextNroPath"].decode()
                    facts["argv"] = romfs["nextArgv"].decode()
    return facts


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("stage", "build"):
        p = sub.add_parser(name)
        p.add_argument("--nro", required=True, help="the launcher, aw-nx.nro (its NACP and icon are the tile's)")
        p.add_argument("--stub", required=True, help="a folder with the forwarder stub's `main` and `main.npdm`")
        p.add_argument("--out", required=True)
        p.add_argument("--video-capture", type=int, default=2, choices=(0, 1, 2),
                       help="the control data's video capture: 2 (the default) lets the system record "
                            "and SysDVR stream, and the loader leaves 96 MB for the recorder; 0 keeps them for the game")
        p.add_argument("--id", help="the title id (default switch/TILE_ID)")
        p.add_argument("--nro-path", default=NRO_PATH,
                       help="the NRO the tile starts, as the console names it (default %s)" % NRO_PATH)
        if name == "build":
            p.add_argument("--hacbrewpack", required=True)
            p.add_argument("--keys", required=True, help="your own console's prod.keys")
            p.add_argument("--plaintext", action="store_true", help="(a test) sections left unencrypted")
    p = sub.add_parser("inspect")
    p.add_argument("nsp")
    p.add_argument("--keys", required=True)
    sub.add_parser("id")
    args = parser.parse_args()
    try:
        if args.command == "id":
            tile_id = read_tile_id()
            print("%016X" % tile_id)
            problems = id_problems(tile_id)
            for problem in problems:
                print("PROBLEM:", problem, file=sys.stderr)
            return 1 if problems else 0
        if args.command == "inspect":
            facts = inspect(args.nsp, args.keys)
            print("files:", ", ".join(facts["files"]))
            for name, kind, program in facts["ncas"]:
                print(f"  {name}: content type {kind}, title id {program:016X}")
            if "nacp" in facts:
                n = facts["nacp"]
                print(f"control: {n['name']} / {n['author']} {n['version']}, video capture "
                      f"{VIDEO_CAPTURE_WORDS[n['video_capture']]}, {len(facts['icons'])} icons")
            if "npdm" in facts:
                print("program NPDM: id %016X range %016X-%016X" % facts["npdm"])
            if "nro_path" in facts:
                print("starts:", facts["nro_path"])
            return 0
        tile_id = parse_id(args.id) if args.id else read_tile_id()
        if args.command == "stage":
            facts = stage(args.nro, args.stub, args.out, tile_id, args.video_capture, args.nro_path)
            say_facts(facts, "staged in %s:" % args.out)
            return 1 if facts["problems"] else 0
        facts = build(args.nro, args.stub, args.hacbrewpack, args.keys, args.out, tile_id, args.video_capture,
                      args.plaintext, args.nro_path)
        print("made:", facts["nsp"])
        return 0
    except TileError as error:
        print("home_tile:", error, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
