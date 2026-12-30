#!/usr/bin/env bash
# aw-nx in one command: from your own discs to a folder that goes on the SD card.
#
#   bash switch/setup.sh --game-iso "<Game Disc>.iso" --install-iso "<Install Disc>.iso"
#
# Ubuntu 24.04 or WSL2 (Windows: `wsl --install -d Ubuntu-24.04`). The first run
# installs what it needs (clang 18, CMake, devkitPro's Switch tools), downloads
# the prebuilt NVK graphics driver, recompiles the game's executables, builds the
# campaign, both multiplayers and the launcher, and puts everything with the
# disc's files in out/sd/. Copy what is in out/sd/ to the root of the SD card.
# About an hour on 8 cores; a run again picks up where the last stopped.
#
#   --game-iso <file>     the Game Disc's image (2014, USA/Europe)
#   --install-iso <file>  the Install Disc's image: multiplayer's and Exo Survival's files
#   --dlc <folder>        optional: your title update and map packs as copied off the
#                         console (Content/0000000000000000/41560914); adds multiplayer
#                         with title update 17, the map packs and Exo Zombies
#   --xex-dir <folder>    instead of --game-iso, for the build only: default.xex and
#                         default_mp.xex (the launcher's "Prepare files for building online")
#   --xexp <file>         instead of --dlc, for the build only: the title update's default_mp.xexp
#   --sd <folder>         where the SD card's files go (default out/sd; an SD card mounted
#                         in WSL, such as /mnt/e, works)
#   --no-sd               build the programs only (out/switch-*/*.nro)
#   --titles "<list>"     which programs: aw (campaign), awmp (multiplayer), awmp17
#                         (multiplayer with title update 17); default all that can be built
#   --build <kind>        how the recompiled code is built: plain, direct,
#                         direct-lto, direct-local-vec-single-lto or either of the last two with
#                         -pgo (switch/build_ppc.sh says what each is). Default:
#                         direct-local-vec-single-lto, with -pgo for a title whose profile is in
#                         switch/pgo/. A kind other than plain has its programs in
#                         out/switch-<title>-<kind>/<title>.nro
#   --jobs <n>            parallel compiles (default: by the memory there is, 2 GB each)
#   --build-mesa          build the NVK driver from source instead of downloading it
#   --no-deps             do not install packages (they are there already)
#   --yes                 do not ask before starting
#
# Never share what this makes: the programs contain the game's code, and the
# game's files are yours alone.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

# The NVK driver as switch/build_mesa.sh makes it (MIT; no game code), from the
# release that keeps it.
NVK_COMMIT=1a8c1a66d6f-2
NVK_FILE="aw-nx-nvk-sdk-$NVK_COMMIT.tar.xz"
NVK_URL="https://github.com/yassinsolim/aw-nx/releases/download/nvk-sdk-$NVK_COMMIT/$NVK_FILE"
NVK_SHA256=5d59eacb4ee7f115d380a58224490fb9ddaea773e427be8105fa768765744d5b

usage() { sed -n '2,/^set -euo/{/^set -euo/d;s/^# \{0,1\}//;p}' "$0"; exit "${1:-0}"; }
say() { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }
die() { printf '\n\033[1;31msetup: %s\033[0m\n' "$*" >&2; exit 1; }

GAME_ISO="" INSTALL_ISO="" DLC="" XEX_DIR="" XEXP="" SD="$ROOT/out/sd" TITLES="" JOBS=""
BUILD_MESA=0 DEPS=1 YES=0 BUILD_KIND=""
while [ $# -gt 0 ]; do
    case "$1" in
        --game-iso)    GAME_ISO="$2"; shift 2 ;;
        --install-iso) INSTALL_ISO="$2"; shift 2 ;;
        --dlc)         DLC="$2"; shift 2 ;;
        --xex-dir)     XEX_DIR="$2"; shift 2 ;;
        --xexp)        XEXP="$2"; shift 2 ;;
        --sd)          SD="$2"; shift 2 ;;
        --no-sd)       SD=""; shift ;;
        --titles)      TITLES="$2"; shift 2 ;;
        --build)       BUILD_KIND="$2"; shift 2 ;;
        --jobs)        JOBS="$2"; shift 2 ;;
        --build-mesa)  BUILD_MESA=1; shift ;;
        --no-deps)     DEPS=0; shift ;;
        --yes|-y)      YES=1; shift ;;
        -h|--help)     usage ;;
        *) echo "setup: unknown option $1" >&2; usage 1 ;;
    esac
done

# --build names a kind of build by its folder's suffix. Without it a title is built the fastest
# way measured, with the counts a console made of it where switch/pgo/ has them. switch/build.sh says where a kind's
# program is made (program <title>).
build_as() {
    local title="$1" kind="$BUILD_KIND" options=(); shift
    if [ -z "$kind" ]; then
        kind=direct-local-vec-single-lto
        [ ! -f "switch/pgo/$title.profdata" ] || kind=$kind-pgo
    fi
    case "$kind" in
        plain) ;;
        direct)         options=(DIRECT=1) ;;
        direct-lto)     options=(DIRECT=1 LTO=1) ;;
        direct-lto-pgo) options=(DIRECT=1 LTO=1 PGO=use) ;;
        direct-local-vec-single-lto)     options=(AW_NX_SP_UNMARKED=1 DIRECT=1 LOCAL=1 VECTORS=1 SINGLES=1 LTO=1) ;;
        direct-local-vec-single-lto-pgo) options=(AW_NX_SP_UNMARKED=1 DIRECT=1 LOCAL=1 VECTORS=1 SINGLES=1 LTO=1 PGO=use) ;;
    esac
    env "${options[@]}" TITLE="$title" "$@" bash switch/build.sh
}
program() { build_as "$1" PRINT=folder; }
case "$BUILD_KIND" in
    ""|plain|direct|direct-lto|direct-lto-pgo|direct-local-vec-single-lto|direct-local-vec-single-lto-pgo) ;;
    *) die "--build: plain, direct, direct-lto, direct-local-vec-single-lto or either of the last two with -pgo, not $BUILD_KIND" ;;
esac

# ---- what there is to work from --------------------------------------------
[ "$(uname -s)" = Linux ] || die "run this in Ubuntu 24.04 or WSL2"
[ -n "$GAME_ISO" ] || [ -n "$XEX_DIR" ] || die "--game-iso (or --xex-dir) is needed; --help says more"
[ -z "$GAME_ISO" ] || [ -f "$GAME_ISO" ] || die "$GAME_ISO is not there"
[ -z "$INSTALL_ISO" ] || [ -f "$INSTALL_ISO" ] || die "$INSTALL_ISO is not there"
[ -z "$DLC" ] || [ -d "$DLC" ] || die "$DLC is not a folder"
[ -z "$XEX_DIR" ] || [ -d "$XEX_DIR" ] || die "$XEX_DIR is not a folder"
[ -z "$XEXP" ] || [ -f "$XEXP" ] || die "$XEXP is not there"
case "$ROOT" in /mnt/[a-z]/*) echo "note: the checkout is on a Windows drive ($ROOT); in WSL a clone in your Linux home builds several times faster." ;; esac

if [ -z "$TITLES" ]; then
    TITLES="aw awmp"
    if [ -n "$XEXP" ] || [ -f aw/tu17/default_mp.xexp ]; then
        TITLES="$TITLES awmp17"
    elif [ -n "$DLC" ] && [[ $'\n'"$(python3 tools/aw_dlc.py "$DLC")" == *$'\n'"update "* ]]; then
        TITLES="$TITLES awmp17"
    fi
fi
for t in $TITLES; do
    case "$t" in aw|awmp|awmp17) ;; *) die "--titles: aw, awmp or awmp17, not $t" ;; esac
done
if [[ " $TITLES " == *" awmp17 "* ]] && [ -z "$XEXP" ] && [ -z "$DLC" ] && [ ! -f aw/tu17/default_mp.xexp ]; then
    die "awmp17 needs your title update: --dlc <folder> or --xexp <file>"
fi

if [ -z "$JOBS" ]; then
    memory=$(awk '/MemTotal/ { print int($2 / 1048576) }' /proc/meminfo)
    JOBS=$(( memory / 2 )); [ "$JOBS" -ge 1 ] || JOBS=1
    [ "$JOBS" -le "$(nproc)" ] || JOBS=$(nproc)
fi

free=$(df -Pk "$ROOT" | awk 'NR == 2 { print int($4 / 1048576) }')
need=6; [ -n "$SD" ] && [ -n "$GAME_ISO" ] && need=$(( need + 14 ))
echo "aw-nx $(cat switch/VERSION) setup"
echo "  programs:   $TITLES"
echo "  from:       ${GAME_ISO:-$XEX_DIR}${INSTALL_ISO:+, $INSTALL_ISO}${DLC:+, $DLC}${XEXP:+, $XEXP}"
echo "  SD files:   ${SD:-(none, --no-sd)}"
echo "  compiles:   $JOBS at a time"
echo "  disk:       $free GB free here, about $need GB needed"
[ "$free" -ge "$need" ] || echo "  warning: that may not be enough space"
echo "Use only discs and downloads you own, and never share what this makes."
if [ "$YES" != 1 ]; then
    read -r -p "Start? [Y/n] " answer
    case "$answer" in ""|y|Y|yes) ;; *) exit 0 ;; esac
fi

SUDO=""
[ "$(id -u)" = 0 ] || SUDO="sudo"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"

# ---- the tools -------------------------------------------------------------
if [ "$DEPS" = 1 ]; then
    say "packages: clang 18, CMake, Ninja, Python"
    $SUDO apt-get update -q
    $SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y -q --no-install-recommends \
        clang-18 lld-18 llvm-18 cmake ninja-build python3 git curl wget ca-certificates xz-utils \
        dos2unix pkg-config
fi
# devkitPro installed some other way (its Docker image, by hand) is used as it is.
devkitpro_complete() {
    for file in devkitA64/bin/aarch64-none-elf-gcc tools/bin/elf2nro libnx/lib/libnx.a cmake/Switch.cmake \
        portlibs/switch/lib/libz.a portlibs/switch/lib/libexpat.a portlibs/switch/lib/libzstd.a; do
        [ -e "$DEVKITPRO/$file" ] || return 1
    done
}
if [ "$DEPS" = 1 ] && ! devkitpro_complete; then
    pacman="$DEVKITPRO/pacman/bin/pacman"
    if [ ! -x "$pacman" ] && command -v dkp-pacman >/dev/null; then pacman=$(command -v dkp-pacman); fi
    if [ ! -x "$pacman" ]; then
        say "devkitPro's package manager (https://devkitpro.org/wiki/devkitPro_pacman)"
        # WSL may have no /etc/mtab, which pacman needs.
        [ -e /etc/mtab ] || $SUDO ln -s /proc/self/mounts /etc/mtab
        installer=$(mktemp)
        wget -q -O "$installer" https://apt.devkitpro.org/install-devkitpro-pacman ||
            die "could not download devkitPro's installer; install devkitPro pacman by hand (https://devkitpro.org/wiki/devkitPro_pacman) and run this again"
        $SUDO bash "$installer" < /dev/null
        rm -f "$installer"
        pacman="$DEVKITPRO/pacman/bin/pacman"
        [ -x "$pacman" ] || pacman=$(command -v dkp-pacman) || die "devkitPro pacman did not install"
    fi
    say "devkitPro: the Switch's compiler, libnx and three libraries"
    $SUDO "$pacman" -Sy --noconfirm --needed switch-dev switch-zlib switch-libexpat switch-libzstd
fi
for tool in clang-18 cmake ninja python3 aarch64-none-elf-gcc elf2nro; do
    command -v "$tool" >/dev/null || die "$tool is missing (run without --no-deps)"
done
[ -f "$DEVKITPRO/portlibs/switch/lib/libexpat.a" ] || die "devkitPro's switch-libexpat is missing"
[ -f "$DEVKITPRO/portlibs/switch/lib/libzstd.a" ] || die "devkitPro's switch-libzstd is missing"

# ---- the graphics driver ---------------------------------------------------
MESA_DIR="$ROOT/out/mesa"
NVK_SDK="$ROOT/out/nvk-sdk"
if [ "$BUILD_MESA" = 1 ]; then
    NVK_SDK="$MESA_DIR/mesa-unified-install/opt/devkitpro/portlibs/switch"
    if [ ! -f "$NVK_SDK/lib/libvulkan.a" ]; then
        say "the NVK driver, from source (Rust, Meson and LLVM's development files first)"
        $SUDO bash switch/install_deps.sh
        MESA_DIR="$MESA_DIR" JOBS="$JOBS" bash switch/build_mesa.sh
    fi
elif [ ! -f "$NVK_SDK/lib/libvulkan.a" ]; then
    say "the NVK driver, prebuilt ($NVK_FILE)"
    mkdir -p out
    if ! echo "$NVK_SHA256  out/$NVK_FILE" | sha256sum -c --status - 2>/dev/null; then
        curl -fL --retry 3 -o "out/$NVK_FILE" "$NVK_URL" || die "could not download $NVK_URL (--build-mesa builds it instead)"
        echo "$NVK_SHA256  out/$NVK_FILE" | sha256sum -c --quiet - || die "out/$NVK_FILE is not the expected file"
    fi
    rm -rf "$NVK_SDK" && tar -xJf "out/$NVK_FILE" -C out && rm -f "out/$NVK_FILE"
fi
[ -f "$NVK_SDK/lib/libvulkan.a" ] || die "no NVK driver in $NVK_SDK"

# ---- the programs ----------------------------------------------------------
for t in $TITLES; do
    say "$t: recompile, compile and link (the longest step)"
    build_as "$t" JOBS="$JOBS" MESA_DIR="$MESA_DIR" NVK_SDK="$NVK_SDK" \
        ISO="$GAME_ISO" XEX_DIR="$XEX_DIR" DLC="$DLC" XEXP="$XEXP"
done
say "the launcher"
cmake -S switch/launcher -B out/switch-launcher -G Ninja -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" > /dev/null
ninja -C out/switch-launcher
python3 tools/nro_icon.py --nro out/switch-launcher/aw-nx.nro

# ---- the SD card -----------------------------------------------------------
if [ -n "$SD" ]; then
    say "the SD card's files, in $SD"
    mkdir -p "$SD/switch/aw-nx" "$SD/aw-nx/bin" "$SD/aw-nx/dlc" out/logs
    cp out/switch-launcher/aw-nx.nro "$SD/switch/aw-nx/aw-nx.nro"
    for t in $TITLES; do cp "$(program "$t")/$t.nro" "$SD/aw-nx/bin/$t.nro"; done
    if [ -n "$GAME_ISO" ]; then
        echo "the Game Disc's files"
        python3 tools/xdvdfs.py "$GAME_ISO" "$SD/aw-nx/game" > out/logs/sd_game.log
        tail -n 2 out/logs/sd_game.log
    fi
    if [ -n "$INSTALL_ISO" ]; then
        echo "the Install Disc's content folder"
        python3 tools/xdvdfs.py "$INSTALL_ISO" "$SD/aw-nx/dlc" content/ > out/logs/sd_install.log
        tail -n 2 out/logs/sd_install.log
    fi
    if [ -n "$DLC" ]; then
        echo "your title update and packs"
        listing=$(python3 tools/aw_dlc.py "$DLC")
        while IFS= read -r line; do
            case "$line" in
                "update "*|"pack "*)
                    package="${line#* }"; package="${package%%$'\t'*}"
                    bash switch/sd_copy.sh "$package" "$SD/aw-nx/dlc" ;;
                "bad "*) echo "  skipped: ${line#bad }" ;;
            esac
        done <<< "$listing"
    fi
fi

say "done"
for t in $TITLES; do ls -la "$(program "$t")/$t.nro"; done
if [ -n "$SD" ]; then
    cat <<EOF

Copy everything in $SD to the root of your SD card (it adds the folders
switch/aw-nx and aw-nx). On the Switch, hold R while starting any game to open
the Homebrew Menu with the game's memory, and choose Call of Duty: Advanced
Warfare. The Homebrew Menu from the album has too little memory for it.
EOF
fi
