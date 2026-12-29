#!/usr/bin/env bash
# Builds the recompiled code of one title (TITLE=aw|awmp|awmp17) into
# out/switch-ppc-<title>/libppc_<title>.a with clang.
#
# How it is optimised (switch/ppc/CMakeLists.txt), each off unless asked, and
# each combination in a folder of its own, out/switch-ppc-<title><-suffix>:
#   DIRECT=1          a call of a function nothing hooks goes to the function
#                     itself (tools/direct_calls.py)                -direct
#   LOCAL=1           with DIRECT=1: the argument registers no other function
#                     reads are locals (tools/local_registers.py)   -local
#   VECTORS=1         a guest vector's bytes are turned round, and its packed
#                     normals handled, by operations the compiler knows
#                     (switch/ppc/guest_vector.h)                   -vec
#   SINGLES=1         operations of single precision are the processor's
#                     (tools/single_floats.py)                      -single
#   LTO=1             the generated files are optimised together (ThinLTO),
#                     JOBS modules at a time                        -lto
#   PGO=generate      the library counts what runs and writes it to the SD
#                     card (switch/pgo/counters.cpp)                -pgogen
#   PGO=use           optimised with PGO_PROFILE, by default
#                     switch/pgo/<title>.profdata                   -pgo
# A profile is of one combination: count and use with the same DIRECT, LOCAL and LTO.
#   FP_EXACT=0        the negated multiply-adds as the recompiler wrote
#                     them, a NaN's sign flipped (the build before
#                     5 December 2026), for a console to compare    -fpgen
#   FP_AS_WRITTEN=1   -frounding-math: each floating-point operation is
#                     compiled where and as it is written        -fpwritten
#   PRINT=folder      only says which folder that is (switch/build.sh asks)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TITLE="${TITLE:-aw}"
JOBS="${JOBS:-2}"
DIRECT="${DIRECT:-0}"
LTO="${LTO:-0}"
PGO="${PGO:-}"
SUFFIX=""
OPTIONS=(-DAW_NX_DIRECT_CALLS=OFF -DAW_NX_LTO=OFF "-DAW_NX_PGO=$PGO" -DAW_NX_FP_EXACT=ON -DAW_NX_FP_AS_WRITTEN=OFF -DAW_NX_LOCAL_REGISTERS=OFF -DAW_NX_VECTORS=OFF -DAW_NX_SINGLES=OFF)
if [ "$DIRECT" = 1 ]; then SUFFIX="$SUFFIX-direct"; OPTIONS[0]=-DAW_NX_DIRECT_CALLS=ON; fi
if [ "${LOCAL:-0}" = 1 ]; then SUFFIX="$SUFFIX-local"; OPTIONS[5]=-DAW_NX_LOCAL_REGISTERS=ON; fi
if [ "${VECTORS:-0}" = 1 ]; then SUFFIX="$SUFFIX-vec"; OPTIONS[6]=-DAW_NX_VECTORS=ON; fi
if [ "${SINGLES:-0}" = 1 ]; then SUFFIX="$SUFFIX-single"; OPTIONS[7]=-DAW_NX_SINGLES=ON; fi
if [ "$LTO" = 1 ]; then SUFFIX="$SUFFIX-lto"; OPTIONS[1]=-DAW_NX_LTO=ON; OPTIONS+=("-DAW_NX_LTO_JOBS=$JOBS"); fi
if [ "${FP_EXACT:-1}" = 0 ]; then SUFFIX="$SUFFIX-fpgen"; OPTIONS[3]=-DAW_NX_FP_EXACT=OFF; fi
if [ "${FP_AS_WRITTEN:-0}" = 1 ]; then SUFFIX="$SUFFIX-fpwritten"; OPTIONS[4]=-DAW_NX_FP_AS_WRITTEN=ON; fi
case "$PGO" in
    "") ;;
    generate) SUFFIX="$SUFFIX-pgogen" ;;
    use) SUFFIX="$SUFFIX-pgo"
         # Named every time: a folder configured with another profile would keep that one.
         OPTIONS+=("-DAW_NX_PGO_PROFILE=${PGO_PROFILE:-$ROOT/switch/pgo/$TITLE.profdata}") ;;
    *) echo "PGO: generate or use, not $PGO" >&2; exit 1 ;;
esac
BUILD="$ROOT/out/switch-ppc-$TITLE$SUFFIX"
if [ "${PRINT:-}" = folder ]; then echo "$BUILD"; exit 0; fi
dos2unix -q "$ROOT/switch/cmake/"*.cmake "$ROOT/switch/ppc/CMakeLists.txt" 2>/dev/null || true
cmake -S "$ROOT/switch/ppc" -B "$BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/switch/cmake/switch-clang.cmake" \
    -DAW_NX_TITLE="$TITLE" -DAW_NX_SP_UNMARKED="${AW_NX_SP_UNMARKED:-0}" "${OPTIONS[@]}"
cmake --build "$BUILD" -j "$JOBS"
ls -la "$BUILD"/libppc_"$TITLE".a
