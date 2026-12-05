#!/usr/bin/env bash
# The Advanced Warfare tile for the Switch's HOME menu, from your own console's keys.
#
#   bash switch/home_tile.sh --keys /path/to/prod.keys
#
# Makes out/home-tile/aw-nx-home-tile [0541574E58000000].nsp: a small title, "Call of Duty: Advanced
# Warfare" with the project's own icon, that starts sdmc:/switch/aw-nx/aw-nx.nro (the launcher) as a
# game with the console's full memory, no R held. Install it on the console with the NSP installer
# you have (Goldleaf, DBI, Awoo, Tinfoil, sphaira); the README's "A tile on the HOME menu" says what
# else the console needs and what the risks are. Ubuntu 24.04 or WSL2, after switch/setup.sh (it
# installs devkitPro and builds the launcher this reads).
#
#   --keys <file>         YOUR console's prod.keys, which Lockpick_RCM writes to sdmc:/switch/prod.keys.
#                         Never share it. hacBrewPack reads it here, on your PC; nothing leaves your
#                         machine and nothing this makes contains a key.
#   --nro <file>          the launcher (default out/switch-launcher/aw-nx.nro): its name, version and
#                         icon are the tile's
#   --nro-path <path>     the NRO the tile starts, as the console names it (default
#                         sdmc:/switch/aw-nx/aw-nx.nro, where setup.sh puts the launcher)
#   --out <folder>        where the NSP goes (default out/home-tile)
#   --video-capture <n>   2 (default): the system may record video and SysDVR may stream, which takes
#                         96 MB of the game's memory; 0 keeps them for the game and gives up both
#   --jobs <n>            parallel compiles (default 4)
#   --self-test           make a package with throw-away keys it invents (a package no console would
#                         take) and read it back: checks this script, the two tools and the format
#
# Two tools are fetched at pinned commits and built on your PC, neither is stored in this repository:
#   nx-hbloader's forwarder build (rlaphoenix/NTON, rom/, ISC): the program the tile runs
#   hacBrewPack (rlaphoenix/hacBrewPack, a mirror of The-4n's, GPL-2.0): packs the files into an NSP
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

NTON_URL=https://github.com/rlaphoenix/NTON.git
NTON_COMMIT=8e764dcbd5ccb481a50eeda052cc74fd8cdb181f
HBP_URL=https://github.com/rlaphoenix/hacBrewPack.git
HBP_COMMIT=745b16ecfc9ce055743067d200572204cb2aac6c

say() { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }
die() { printf '\n\033[1;31mhome_tile: %s\033[0m\n' "$*" >&2; exit 1; }

KEYS="" NRO="out/switch-launcher/aw-nx.nro" OUT="out/home-tile" VIDEO=2 JOBS=4 SELF_TEST=0
NRO_PATH="sdmc:/switch/aw-nx/aw-nx.nro"
while [ $# -gt 0 ]; do
    case "$1" in
        --keys)          KEYS="$2"; shift 2 ;;
        --nro)           NRO="$2"; shift 2 ;;
        --nro-path)      NRO_PATH="$2"; shift 2 ;;
        --out)           OUT="$2"; shift 2 ;;
        --video-capture) VIDEO="$2"; shift 2 ;;
        --jobs)          JOBS="$2"; shift 2 ;;
        --self-test)     SELF_TEST=1; shift ;;
        -h|--help)       sed -n '2,/^set -euo/{/^set -euo/d;s/^# \{0,1\}//;p}' "$0"; exit 0 ;;
        *) die "unknown option $1 (--help)" ;;
    esac
done

[ "$(uname -s)" = Linux ] || die "run this in Ubuntu 24.04 or WSL2"
[ -f "$NRO" ] || die "$NRO is not there: run switch/setup.sh first (it builds the launcher), or give --nro"
[ "$SELF_TEST" = 1 ] || [ -n "$KEYS" ] || die "--keys <prod.keys> is needed: your own console's keys (--help)"
[ "$SELF_TEST" = 1 ] || [ -f "$KEYS" ] || die "$KEYS is not there"
for tool in git make gcc python3; do
    command -v "$tool" > /dev/null || die "$tool is missing (sudo apt-get install git make gcc python3)"
done
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"
for file in devkitA64/bin/aarch64-none-elf-gcc tools/bin/npdmtool tools/bin/elf2nso libnx/switch_rules; do
    [ -e "$DEVKITPRO/$file" ] || die "devkitPro's $file is missing: run switch/setup.sh first, or install devkitPro's switch-dev group"
done

TOOLS="$ROOT/out/home-tile-tools"
mkdir -p "$TOOLS"

# A repository at one commit and no other, whatever its branches do later.
fetch() {   # url commit folder
    local url="$1" commit="$2" dir="$3"
    if [ ! -d "$dir/.git" ]; then
        mkdir -p "$dir"
        git -C "$dir" init -q
        git -C "$dir" remote add origin "$url"
    fi
    if [ "$(git -C "$dir" rev-parse -q --verify HEAD 2> /dev/null || true)" != "$commit" ]; then
        git -C "$dir" fetch -q --depth 1 origin "$commit" || die "could not fetch $url at $commit"
        git -C "$dir" checkout -q --force --detach FETCH_HEAD
    fi
    [ "$(git -C "$dir" rev-parse HEAD)" = "$commit" ] || die "$dir is not at $commit"
    git -C "$dir" clean -fdxq
}

say "the forwarder's program: nx-hbloader's forwarder build, from source (NTON $NTON_COMMIT)"
fetch "$NTON_URL" "$NTON_COMMIT" "$TOOLS/NTON"
# rom/ has a folder named Romfs, which its Makefile does not look for on a case-sensitive disk; the
# program's RomFS is the tile's own, so none is built into it.
make -C "$TOOLS/NTON/rom" RELEASE=1 ROMFS= -j"$JOBS" > "$TOOLS/stub.log" 2>&1 || { tail -n 20 "$TOOLS/stub.log"; die "the forwarder stub did not build"; }
mkdir -p "$TOOLS/stub"
cp "$TOOLS/NTON/rom/hbl.nso" "$TOOLS/stub/main"
cp "$TOOLS/NTON/rom/hbl.npdm" "$TOOLS/stub/main.npdm"

say "hacBrewPack (source at $HBP_COMMIT)"
fetch "$HBP_URL" "$HBP_COMMIT" "$TOOLS/hacBrewPack"
cp "$TOOLS/hacBrewPack/config.mk.template" "$TOOLS/hacBrewPack/config.mk"
make -C "$TOOLS/hacBrewPack" -j"$JOBS" > "$TOOLS/hacbrewpack.log" 2>&1 || { tail -n 20 "$TOOLS/hacbrewpack.log"; die "hacBrewPack did not build"; }

if [ "$SELF_TEST" = 1 ]; then
    say "throw-away keys, made here and now: not from any console"
    KEYS="$TOOLS/throwaway.keys"
    python3 - "$KEYS" << 'PY'
import os, sys
with open(sys.argv[1], "w") as f:
    f.write("header_key = %s\nkey_area_key_application_00 = %s\n" % (os.urandom(32).hex(), os.urandom(16).hex()))
PY
    OUT="$TOOLS/self-test"
    rm -rf "$OUT"
fi

say "the tile's package"
mkdir -p "$OUT"
python3 switch/home_tile.py build --nro "$NRO" --stub "$TOOLS/stub" --hacbrewpack "$TOOLS/hacBrewPack/hacbrewpack" \
    --keys "$KEYS" --out "$OUT" --video-capture "$VIDEO" --nro-path "$NRO_PATH" | tee "$OUT/home-tile.txt"
NSP="$(ls "$OUT"/*.nsp)"
if python3 -c 'import cryptography' 2> /dev/null; then
    say "read back from the NSP"
    python3 switch/home_tile.py inspect "$NSP" --keys "$KEYS"
else
    echo "(python3's cryptography package is not installed: the NSP was not read back; pip install cryptography)"
fi
sha256sum "$NSP"

if [ "$SELF_TEST" = 1 ]; then
    rm -f "$KEYS"
    say "self-test done: that package was made with throw-away keys and no console takes it"
else
    cat << EOF

Done: $NSP
Copy it to the SD card and install it with your NSP installer, then start the tile from the HOME menu
(not with R held). Installing it is installing a homebrew NSP, which has got consoles banned when they
reached Nintendo's servers: only on a console that never does (offline, or with them blocked). The README's
"A tile on the HOME menu" has the risk, what the console needs, how to remove it, and what a firmware
update does.
EOF
fi
