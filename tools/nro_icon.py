#!/usr/bin/env python3
"""The Homebrew Menu icon of every aw-nx NRO: switch/icon.jpg, made from our own art.

The picture is the project's Advanced Warfare icon (the emblem of the Android
port: a violet reticle ring, a chevron and the "AW" plate, in Oxanium
ExtraBold, SIL OFL 1.1), the same one the PortZone store shows
(store/icons/aw-nx.png). switch/icon-source.png is its 512-pixel master,
rendered by the preview renderer of tools/app_icons.py in aw-recomp without the
round mask, from vector shapes and the OFL font alone. Nothing of the game's
artwork, logos or fonts is in it. GPL-3.0, like the rest of the repository.

    tools/nro_icon.py                  writes switch/icon.jpg from the master
    tools/nro_icon.py --check          checks switch/icon.jpg: a 256x256 baseline
                                       JPEG without EXIF, a thumbnail or a colour
                                       profile, under 128 KB, and (with Pillow)
                                       the picture the master gives
    tools/nro_icon.py --nro FILE...    takes the icon out of each built NRO (the
                                       asset section after the program, "ASET")
                                       and fails unless it is byte for byte
                                       switch/icon.jpg
    tools/nro_icon.py --nro FILE --extract icon.jpg   and keeps the copy
    tools/nro_icon.py --nro FILE --icon other.jpg     compares with another JPEG (a
                                       player's own, given to the build as AW_NX_ICON)

Writing needs Pillow; the checks of the JPEG's structure and of an NRO use the
standard library only (CI runs them on a build's output, and so does
switch/setup.sh). The JPEG is the one the console takes: 256x256, baseline (not
progressive), 4:4:4, the standard tables, nothing but the JFIF header ahead of
the picture.
"""
import argparse
import os
import struct
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
SOURCE = os.path.join(ROOT, "switch", "icon-source.png")
ICON = os.path.join(ROOT, "switch", "icon.jpg")
SIZE = 256
QUALITY = 90
MAX_BYTES = 128 * 1024   # an icon is kept well under this: the Homebrew Menu loads it whole
# libjpeg versions round a little differently: a rebuilt picture may differ
# from the committed one by this much, on average, in a channel's 0..255.
TOLERANCE = 1.5


def rel(path):
    try:
        return os.path.relpath(path, ROOT).replace(os.sep, "/")
    except ValueError:      # another drive
        return str(path)


def make(source=SOURCE):
    from PIL import Image
    with Image.open(source) as master:
        picture = master.convert("RGB").resize((SIZE, SIZE), Image.LANCZOS)
    from io import BytesIO
    out = BytesIO()
    # No exif, icc_profile or comment is passed, so none is written; Pillow's
    # JFIF header has no thumbnail.
    picture.save(out, "JPEG", quality=QUALITY, subsampling=0, optimize=False, progressive=False)
    return out.getvalue()


def jpeg_facts(data):
    """(width, height, baseline, markers) of a JPEG, by walking its segments."""
    if data[:2] != b"\xff\xd8":
        raise ValueError("not a JPEG (no SOI)")
    position, markers, frame = 2, [], None
    while position + 4 <= len(data):
        if data[position] != 0xFF:
            raise ValueError(f"expected a marker at {position}")
        marker = data[position + 1]
        if marker == 0xFF:      # fill
            position += 1
            continue
        if marker == 0xDA:      # the scan: what follows is entropy-coded
            markers.append(marker)
            break
        length = struct.unpack(">H", data[position + 2:position + 4])[0]
        markers.append(marker)
        if marker in (0xC0, 0xC1, 0xC2):
            precision, height, width, components = struct.unpack(">BHHB", data[position + 4:position + 10])
            sampling = [data[position + 11 + 3 * i] for i in range(components)]
            frame = (width, height, marker == 0xC0, sampling)
        elif marker in (0xC3, 0xC5, 0xC6, 0xC7, 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF):
            frame = (0, 0, False, [])
        if marker == 0xE0 and data[position + 4:position + 9] == b"JFIF\0":
            # JFIF version(2), units, density(4), thumbnail w, h
            if data[position + 16] or data[position + 17]:
                raise ValueError("the JFIF header carries a thumbnail")
        position += 2 + length
    if frame is None:
        raise ValueError("no frame header")
    return frame, markers


def check_structure(data, what):
    problems = []
    try:
        (width, height, baseline, sampling), markers = jpeg_facts(data)
    except ValueError as error:
        return [f"{what}: {error}"]
    if (width, height) != (SIZE, SIZE):
        problems.append(f"{what}: {width}x{height}, the Switch takes {SIZE}x{SIZE}")
    if not baseline:
        problems.append(f"{what}: not a baseline JPEG (progressive or another coding)")
    if len(data) >= MAX_BYTES:
        problems.append(f"{what}: {len(data)} bytes, over {MAX_BYTES}")
    extra = [m for m in markers if 0xE0 <= m <= 0xEF and m != 0xE0] + [m for m in markers if m == 0xFE]
    if extra:
        problems.append(f"{what}: has EXIF, a profile or a comment (markers {[hex(m) for m in extra]})")
    if sampling and any(s != 0x11 for s in sampling):
        problems.append(f"{what}: chroma is subsampled; the icon is written 4:4:4")
    return problems


def check_icon(path=ICON):
    with open(path, "rb") as f:
        data = f.read()
    problems = check_structure(data, rel(path))
    try:
        from PIL import Image
        import io
    except ImportError:
        print("nro_icon: Pillow is not installed, the picture is not compared with the master")
        return problems
    if not problems:
        with Image.open(io.BytesIO(data)) as shown, Image.open(io.BytesIO(make())) as built:
            a, b = shown.convert("RGB").tobytes(), built.convert("RGB").tobytes()
        mean = sum(abs(x - y) for x, y in zip(a, b)) / len(a)
        if mean > TOLERANCE:
            problems.append(f"{rel(path)} is not the master's picture (mean difference {mean:.2f}); "
                            "run tools/nro_icon.py")
    return problems


def nro_icon(path):
    """The icon bytes in an NRO's asset section."""
    with open(path, "rb") as f:
        data = f.read()
    if data[0x10:0x14] != b"NRO0":
        raise ValueError(f"{path} is not an NRO (no NRO0 at 0x10)")
    program_size = struct.unpack_from("<I", data, 0x18)[0]
    if data[program_size:program_size + 4] != b"ASET":
        raise ValueError(f"{path} has no asset section ('ASET' at {program_size:#x}), so no icon: "
                         "libnx's elf2nro adds one only with --icon")
    # version u32 (after the magic), then {offset, size} of the icon, the NACP and the RomFS,
    # each offset from the start of this header
    icon_offset, icon_size = struct.unpack_from("<QQ", data, program_size + 8)
    if icon_size == 0:
        raise ValueError(f"{path}: the asset section's icon is empty")
    start = program_size + icon_offset
    if start + icon_size > len(data):
        raise ValueError(f"{path}: the icon runs past the end of the file")
    return data[start:start + icon_size]


def check_nros(paths, extract=None, wanted_file=ICON):
    with open(wanted_file, "rb") as f:
        wanted = f.read()
    problems = []
    for path in paths:
        try:
            found = nro_icon(path)
        except (ValueError, OSError) as error:
            problems.append(str(error))
            continue
        same = found == wanted
        print(f"{path}: icon {len(found)} bytes at the asset section, "
              f"{'identical to ' + rel(wanted_file) if same else 'NOT ' + rel(wanted_file)}")
        if not same:
            problems.append(f"{path}: the NRO's icon is not {rel(wanted_file)} (libnx's default icon?)")
        if extract and len(paths) == 1:
            with open(extract, "wb") as f:
                f.write(found)
            print(f"{path}: icon written to {extract}")
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--check", action="store_true", help="check switch/icon.jpg instead of writing it")
    parser.add_argument("--nro", nargs="+", metavar="FILE", help="compare each NRO's icon with switch/icon.jpg")
    parser.add_argument("--extract", metavar="JPG", help="with one --nro: write its icon here")
    parser.add_argument("--icon", metavar="JPG", default=ICON, help="with --nro: the icon wanted (default switch/icon.jpg)")
    args = parser.parse_args()
    problems = []
    if args.nro:
        problems += check_nros(args.nro, args.extract, args.icon)
    elif args.check:
        problems += check_icon()
        if not problems:
            print(f"switch/icon.jpg: {SIZE}x{SIZE} baseline JPEG, {os.path.getsize(ICON)} bytes: ok")
    else:
        data = make()
        problems += check_structure(data, "the new icon")
        if not problems:
            with open(ICON, "wb") as f:
                f.write(data)
            print(f"wrote {rel(ICON)}: {len(data)} bytes")
    for problem in problems:
        print("nro_icon:", problem, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
