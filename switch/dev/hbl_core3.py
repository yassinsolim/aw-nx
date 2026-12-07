#!/usr/bin/env python3
"""Lets homebrew started by title takeover use the Switch's fourth CPU core.

An application may run on cores 0 to 2; core 3 is the system's. hbl.nsp's
NPDM says so in its ThreadInfo kernel capability, in both its ACID and ACI0,
and an NRO it starts gets that process's limits. This raises the highest
core in both to 3 (aw-nx then has 11% more of the processor with every
thread allowed on it: docs/fourth-core.md, MW2_CPU_CORES in docs/switches.md).
Atmosphere's loader checks ACI0 against ACID but not ACID's signature for
hbl.

    python3 switch/dev/hbl_core3.py hbl.nsp hbl_core3.nsp

Keep the original: copy it to sdmc:/atmosphere/hbl.nsp.orig before putting the
patched one at sdmc:/atmosphere/hbl.nsp. It takes effect at the next title
takeover.

The ThreadInfo word is 0x020073B7 in hbl.nsp: priorities 28 to 59, cores 0 to
2. The patch above makes it 0x030073B7, and leaves the priorities as they were.
Sphaira's forwarder, made with CPU Cores 4, has 0x030073F7: priorities 28 to 63
too. The same word, for a console that is to run as a player's does:

    python3 switch/dev/hbl_core3.py --like-forwarder hbl.nsp hbl_core3.nsp

What an NSP allows, and nothing written:

    python3 switch/dev/hbl_core3.py --show hbl.nsp

The game's log says what it was given: `switch: the process may run on cores`
and `core3: process cores ..., priorities ...`.
"""
import struct
import sys

THREAD_INFO_MASK, THREAD_INFO_BITS = 0xF, 0x7   # the capability's low bits: 0111
# Sphaira's "CPU Cores: 4" (source/owo.cpp, npdm_kernel_flags): priorities 28 to 63, cores 0 to 3.
FORWARDER_FOUR_CORES = 0x030073F7


def pfs0_file(data, wanted):
    if data[:4] != b"PFS0":
        raise SystemExit("not an NSP (PFS0)")
    count, strings = struct.unpack_from("<II", data, 4)
    entries = 0x10
    names = entries + count * 0x18
    base = names + strings
    for i in range(count):
        offset, size, name_at = struct.unpack_from("<QQI", data, entries + i * 0x18)
        name = data[names + name_at:data.index(b"\0", names + name_at)].decode()
        if name == wanted:
            return base + offset, size
    raise SystemExit(f"{wanted} is not in the NSP")


def describe(cap):
    return (f"ThreadInfo {cap:#010x}, priorities {(cap >> 10) & 0x3F} to {(cap >> 4) & 0x3F},"
            f" cores {(cap >> 16) & 0xFF} to {(cap >> 24) & 0xFF}")


def raise_core(data, caps_at, caps_size, where, word=None, show=False):
    """Every ThreadInfo capability in the list: allowed core 3 (the highest core 3, the rest as it was), or
    `word` whole where one is given; only said with `show`. How many were changed."""
    changed = 0
    for at in range(caps_at, caps_at + caps_size, 4):
        cap, = struct.unpack_from("<I", data, at)
        if cap & THREAD_INFO_MASK != THREAD_INFO_BITS:
            continue
        print(f"{where}: {describe(cap)}")
        if show:
            continue
        if word is not None:
            wanted = word
        elif ((cap >> 24) & 0xFF) < 3:
            wanted = (cap & 0x00FFFFFF) | (3 << 24)
        else:
            continue
        if wanted != cap:
            struct.pack_into("<I", data, at, wanted)
            changed += 1
    return changed


def capabilities(data):
    """The two lists of kernel capabilities of main.npdm, ACID's and ACI0's: (where, offset, size)."""
    npdm, size = pfs0_file(data, "main.npdm")
    if data[npdm:npdm + 4] != b"META":
        raise SystemExit("main.npdm has no META header")
    aci0, _, acid, _ = struct.unpack_from("<IIII", data, npdm + 0x70)
    aci0 += npdm
    acid += npdm
    if data[aci0:aci0 + 4] != b"ACI0" or data[acid + 0x200:acid + 0x204] != b"ACID":
        raise SystemExit("main.npdm's ACI0 or ACID is not where its header says")
    return [("ACID", acid + struct.unpack_from("<I", data, acid + 0x230)[0], struct.unpack_from("<I", data, acid + 0x234)[0]),
            ("ACI0", aci0 + struct.unpack_from("<I", data, aci0 + 0x30)[0], struct.unpack_from("<I", data, aci0 + 0x34)[0])]


def main():
    args = sys.argv[1:]
    show = "--show" in args
    like = "--like-forwarder" in args
    files = [a for a in args if not a.startswith("--")]
    unknown = [a for a in args if a.startswith("--") and a not in ("--show", "--like-forwarder")]
    if unknown or (show and (like or len(files) != 1)) or (not show and len(files) != 2):
        raise SystemExit(__doc__)
    with open(files[0], "rb") as source:
        data = bytearray(source.read())
    changed = 0
    for where, at, size in capabilities(data):
        changed += raise_core(data, at, size, where, FORWARDER_FOUR_CORES if like else None, show)
    if show:
        return
    if not changed:
        raise SystemExit("nothing to change: core 3 is allowed already, or no ThreadInfo was found")
    with open(files[1], "wb") as target:
        target.write(data)
    print(f"{files[1]}: core 3 allowed ({changed} capabilities)")


if __name__ == "__main__":
    main()
