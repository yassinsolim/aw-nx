#!/usr/bin/env bash
# Recompiles Advanced Warfare's executables to C++ for the Switch build, the way
# setup/setup.sh does for Android (steps 3-4), without the Android SDK.
#   ISO=<game disc image>   the 2014 game disc (default: the NAS share mounted at /mnt/media)
#   XEX_DIR=<folder>        instead of ISO: a folder with the disc's default.xex and
#                           default_mp.xex (or aw-default.xex and aw-default_mp.xex, the
#                           launcher's "Prepare files for building online")
#   TITLES="aw awmp awmp17" which executables (default: aw, the campaign)
#   DLC=<folder>            for awmp17: the console's 41560914 content folder, with the title
#                           update's package in 000B0000 (default: the NAS share's)
#   XEXP=<file>             for awmp17, instead of DLC: the title update's default_mp.xexp
#   JOBS=<n>                compiles for XenonRecomp's own build (default: nproc)
# Writes aw/tu0/default(_mp).xex, aw/tu17/default_mp.xex, XenonRecomp/ (patched, built) and
# ppc_aw/ (ppc_aw_mp/, ppc_aw_mp_tu17/), all git-ignored.
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ISO=${ISO:-"/mnt/media/Xbox 360 ISOs/Call of Duty - Advanced Warfare (USA, Europe) (En,Fr,De,Es,It,Pl,Ru) (Game Disc).iso"}
TITLES=${TITLES:-aw}
DLC=${DLC:-"/mnt/media/Xbox 360 DLC/Advanced Warfare (41560914)/0000000000000000/41560914"}
JOBS=${JOBS:-$(nproc)}
CLANG=${CLANG:-clang++-18}
XENON=$REPO/XenonRecomp
XENON_COMMIT=$(sed -n 's/^XENON_COMMIT=//p' build.sh)
PATCH=$REPO/patches/xenonrecomp-mw2.patch
# Under Windows (devkitPro's MSYS2, switch/windows/build.ps1) the recompiler is
# built with clang-cl and Microsoft's libraries beforehand, and is a .exe.
EXE=""
case "$(uname -s)" in MSYS*|MINGW*) EXE=.exe ;; esac
XENON_EXE=$XENON/build/XenonRecomp/XenonRecomp$EXE
ANALYSE_EXE=$XENON/build/XenonAnalyse/XenonAnalyse$EXE
LOGS=$REPO/out/logs
mkdir -p "$LOGS" aw/tu0
step() { printf '\n==> %s\n' "$*"; }

step "the disc's executables"
for x in default default_mp; do
    if [ ! -f aw/tu0/$x.xex ]; then
        if [ -n "${XEX_DIR:-}" ]; then
            src=""
            for name in $x.xex aw-$x.xex; do
                if [ -f "$XEX_DIR/$name" ]; then src="$XEX_DIR/$name"; break; fi
            done
            [ -n "$src" ] || { echo "$XEX_DIR has no $x.xex (or aw-$x.xex)" >&2; exit 1; }
            cp "$src" aw/tu0/$x.xex
        else
            python3 tools/xdvdfs.py "$ISO" aw/tu0 $x.xex
        fi
    fi
    python3 tools/check_aw_xex.py aw/tu0/$x.xex || { rm -f aw/tu0/$x.xex; exit 1; }
done

if [ ! -x "$XENON_EXE" ] || [ ! -x "$ANALYSE_EXE" ]; then
    if [ ! -f "$XENON/CMakeLists.txt" ]; then
        step "clone XenonRecomp at ${XENON_COMMIT:0:12} and patch it"
        git clone -q -c core.autocrlf=false https://github.com/hedge-dev/XenonRecomp.git "$XENON"
        git -C "$XENON" checkout -q "$XENON_COMMIT"
        git -C "$XENON" submodule update -q --init --recursive
        git -C "$XENON" apply "$PATCH"
    fi
    step "build XenonRecomp ($CLANG)"
    cmake -S "$XENON" -B "$XENON/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        "-DCMAKE_C_COMPILER=${CLANG/++/}" "-DCMAKE_CXX_COMPILER=$CLANG" > "$LOGS/xenon_configure.log"
    cmake --build "$XENON/build" --target XenonAnalyse XenonRecomp -j "$JOBS" > "$LOGS/xenon_build.log"
fi

# The multiplayer as title update 17 makes it: the update's own patch applied
# to the disc's executable, as setup/setup.sh --dlc does. The game makes it
# again in memory at every start; this copy is for the recompiler.
if [[ " $TITLES " == *" awmp17 "* ]] && [ ! -f aw/tu17/default_mp.xex ]; then
    step "apply the title update's patch to default_mp.xex"
    mkdir -p aw/tu17
    patcher=$XENON/build/xexpatch$EXE
    if [ ! -x "$patcher" ]; then
        "$CLANG" -std=c++20 -O1 -w -DMW2_HAVE_XEX_PATCHER \
            "-I$XENON/XenonUtils" "-I$XENON/thirdparty/simde" "-I$XENON/thirdparty/libmspack/libmspack/mspack" \
            "-I$XENON/thirdparty/tiny-AES-c" "-I$XENON/thirdparty/TinySHA1" \
            tools/xexpatch.cpp runtime/install/xex_patcher_moves.cpp \
            "$XENON/build/XenonUtils/libXenonUtils.a" "$XENON/build/thirdparty/disasm/libdisasm.a" -o "$patcher"
    fi
    if [ -n "${XEXP:-}" ]; then
        cp "$XEXP" aw/tu17/default_mp.xexp
    else
        python3 tools/aw_dlc.py "$DLC" --patch aw/tu17/default_mp.xexp > "$LOGS/extract_update_patch.log" 2>&1
    fi
    "$patcher" aw/tu0/default_mp.xex aw/tu17/default_mp.xexp aw/tu17/default_mp.xex.part > "$LOGS/xexpatch.log" 2>&1
    mv -f aw/tu17/default_mp.xex.part aw/tu17/default_mp.xex
    python3 tools/check_aw_xex.py aw/tu17/default_mp.xex || { rm -f aw/tu17/default_mp.xex; exit 1; }
fi

for t in $TITLES; do
    DIR=aw/tu0
    case "$t" in
        aw)     XEX=default;    PPC=ppc_aw;         TOML=AW.toml;        TABLES=aw_switch_tables.toml;        WANT="207 210 415" ;;
        awmp)   XEX=default_mp; PPC=ppc_aw_mp;      TOML=AWMP.toml;      TABLES=awmp_switch_tables.toml;      WANT="204 230 415" ;;
        awmp17) XEX=default_mp; PPC=ppc_aw_mp_tu17; TOML=AWMP.tu17.toml; TABLES=awmp_switch_tables.tu17.toml; WANT="213 137 415"; DIR=aw/tu17 ;;
        *) echo "TITLES: aw, awmp or awmp17, not $t" >&2; exit 1 ;;
    esac
    export MW2_TITLE=$t MW2_VERSION=tu0
    step "recompile $DIR/$XEX.xex ($t) into $PPC/"
    python3 tools/xexdump.py $DIR/$XEX.xex $DIR/$XEX.pe > "$LOGS/${t}_xexdump.log" 2>&1
    "$ANALYSE_EXE" $DIR/$XEX.xex config/$TABLES > "$LOGS/${t}_analyse.log" 2>&1
    python3 tools/intext_switch_tables.py > "$LOGS/${t}_intext_tables.log" 2>&1
    rm -rf "$PPC" && mkdir "$PPC"
    (cd config && "$XENON_EXE" "$TOML" ../XenonRecomp/XenonUtils/ppc_context.h) > "$LOGS/${t}_recomp.log" 2>&1
    bash switch/mark_stores.sh "$PPC"
    bash switch/tune_ppc.sh "$PPC"
    files=$(find "$PPC" -maxdepth 1 -type f | wc -l)
    tables=$(grep -cF '[[switch]]' "config/$TABLES" || true)
    bad=$(grep -cE 'Unrecognized instruction|trying to jump outside function' "$LOGS/${t}_recomp.log" || true)
    echo "    files $files, jump tables $tables, recompiler errors $bad (the tested disc gives $WANT)"
    python3 tools/genshared.py > "$LOGS/${t}_genshared.log" 2>&1
    python3 tools/gen_kernel_stubs.py > "$LOGS/${t}_stubs.log" 2>&1
done
step "done"
