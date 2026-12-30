#!/usr/bin/env bash
# Builds a Switch program, out/switch-<title>/<title>.nro, from a checkout (WSL2 or
# Ubuntu 24.04, as root, after switch/install_deps.sh and devkitPro):
#   1. switch/recomp.sh     the disc's executable to C++ (once; needs ISO=)
#   2. switch/build_mesa.sh NVK as a static library (once)
#   3. switch/build_ppc.sh  the recompiled code with clang
#   4. cmake + ninja        the runtime with devkitA64, linked into the NRO
# A step whose output is there is skipped; game code recompiled by older tools is
# made again first (switch/ppc_stamp.sh stamps each ppc_* folder with what made
# it); FORCE=1 runs them all again.
#   TITLE=aw|awmp|awmp17    campaign (default), multiplayer, or multiplayer with title
#                           update 17 (its recompile needs DLC= or XEXP=, see switch/recomp.sh)
#   JOBS=<n>                parallel compiles (default 2; the recompiled sources are large)
#   NVK_SDK=<folder>        a ready NVK SDK (lib/libvulkan.a, include/vulkan), such as the
#                           one switch/setup.sh downloads; step 2 is then skipped
#   AW_NX_SP_UNMARKED=1     guest stack stores leave no dirty mark (runtime/mmio_hook.h;
#                           default 0)
#   DIRECT=1 LOCAL=1 VECTORS=1 SINGLES=1 LTO=1 PGO=generate|use FP_EXACT=0 FP_AS_WRITTEN=1
#                           how the recompiled code is built (switch/build_ppc.sh). A
#                           program built with any of them is in a folder of its own,
#                           out/switch-<title>-direct-lto and the like, so that
#                           out/switch-<title> is always the plain one.
#   PRINT=folder            only says which folder this build's program is made in
#                           (switch/setup.sh asks)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TITLE="${TITLE:-aw}"
if [ "${PRINT:-}" = folder ]; then
    PPC_BUILD="$(TITLE="$TITLE" PRINT=folder bash "$ROOT/switch/build_ppc.sh")"
    echo "$ROOT/out/switch-$TITLE${PPC_BUILD#"$ROOT/out/switch-ppc-$TITLE"}"
    exit 0
fi
JOBS="${JOBS:-2}"
MESA_DIR="${MESA_DIR:-/root/nx/mesa}"
NVK_SDK="${NVK_SDK:-$MESA_DIR/mesa-unified-install/opt/devkitpro/portlibs/switch}"
FORCE="${FORCE:-0}"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="$DEVKITPRO/devkitA64/bin:$DEVKITPRO/tools/bin:$PATH"

case "$TITLE" in
    aw)     PPC_DIR="$ROOT/ppc_aw" ;;
    awmp)   PPC_DIR="$ROOT/ppc_aw_mp" ;;
    awmp17) PPC_DIR="$ROOT/ppc_aw_mp_tu17" ;;
    *) echo "TITLE: aw, awmp or awmp17, not $TITLE" >&2; exit 1 ;;
esac
# A folder whose stamp is missing was made by tools older than the stamp (or than
# the timebase patch), or a recompile stopped part-way: make it again, and say why
# (switch/ppc_stamp.sh); FORCE=1 does not wait for the stamp's say. ppc_stamp.sh
# answers 0 (stale), 1 (current) and nothing else: anything else is the script
# failing, and must stop the build, not read as "current".
stamp_rc=0 why=
if [ "$FORCE" != 1 ]; then
    why=$(bash "$ROOT/switch/ppc_stamp.sh" need "$ROOT" "$PPC_DIR") || stamp_rc=$?
    [ "$stamp_rc" -le 1 ] || { echo "build.sh: switch/ppc_stamp.sh failed ($stamp_rc); not linking game code of unknown age" >&2; exit 1; }
fi
if [ "$FORCE" = 1 ] || [ "$stamp_rc" = 0 ]; then
    [ -z "$why" ] || echo "$why"
    TITLES="$TITLE" JOBS="$JOBS" bash "$ROOT/switch/recomp.sh"
fi
if [ ! -f "$NVK_SDK/lib/libvulkan.a" ] || { [ "$FORCE" = 1 ] && [ -d "$MESA_DIR/.git" ]; }; then
    MESA_DIR="$MESA_DIR" JOBS="$JOBS" bash "$ROOT/switch/build_mesa.sh"
    NVK_SDK="$MESA_DIR/mesa-unified-install/opt/devkitpro/portlibs/switch"
fi
# Compile-time hints for the script VM and the job worker's nap (the tree made before these steps existed gets them too).
bash "$ROOT/switch/tune_ppc.sh" "$PPC_DIR"
bash "$ROOT/switch/job_nap.sh" "$PPC_DIR"
TITLE="$TITLE" JOBS="$JOBS" bash "$ROOT/switch/build_ppc.sh"
PPC_BUILD="$(TITLE="$TITLE" PRINT=folder bash "$ROOT/switch/build_ppc.sh")"

BUILD="$ROOT/out/switch-$TITLE${PPC_BUILD#"$ROOT/out/switch-ppc-$TITLE"}"
SP_UNMARKED="${AW_NX_SP_UNMARKED:-0}"
if [ ! -f "$BUILD/build.ninja" ]; then
    cmake -S "$ROOT/switch" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" -DAW_NX_TITLE="$TITLE" \
        -DAW_NX_MESA_SDK="$NVK_SDK" -DAW_NX_MESA_SOURCE="$MESA_DIR" -DAW_NX_SP_UNMARKED="$SP_UNMARKED" \
        -DAW_NX_PPC_LIBRARY="$PPC_BUILD/libppc_$TITLE.a"
else
    # The recompiled code was just built with this value: the runtime's takes it too.
    # And the driver is this call's, not the one the folder was made with.
    cmake -S "$ROOT/switch" -B "$BUILD" -DAW_NX_SP_UNMARKED="$SP_UNMARKED" -DAW_NX_MESA_SDK="$NVK_SDK"
fi
# With direct calls, a hook of a function the library calls directly is a second
# definition of it and does not link: say which hook, in plainer words than the
# linker's. And a build that did link is checked whenever the library is an
# optimised one: every function the runtime defines is a weak symbol of it, and
# none of its calls goes past a weak name (tools/direct_calls.py).
hooks_reached() {
    [ "${DIRECT:-0}" != 1 ] && [ "${LTO:-0}" != 1 ] && return 0
    python3 "$ROOT/tools/direct_calls.py" \
        --library "$PPC_BUILD/libppc_$TITLE.a" --objects "$BUILD" --nm aarch64-none-elf-nm
}
if ! ninja -C "$BUILD" -j "$JOBS"; then
    hooks_reached || true
    exit 1
fi
hooks_reached
# A current stamp is what keeps a trapping program from being relinked at all;
# this is the backstop for one that got linked anyway (switch/check_timebase.sh).
if ! bash "$ROOT/switch/check_timebase.sh" "$BUILD/$TITLE.elf"; then
    echo "build.sh: delete $(basename "$PPC_DIR") and run switch/build.sh again (the recompiled code is remade with the current tools)."
    exit 1
fi
ls -la "$BUILD/$TITLE.nro"
# The project's icon is in the NRO, not libnx's default (tools/nro_icon.py).
python3 "$ROOT/tools/nro_icon.py" --nro "$BUILD/$TITLE.nro"
