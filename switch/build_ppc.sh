#!/usr/bin/env bash
# Builds the recompiled code of one title (TITLE=aw|awmp|awmp17) into
# out/switch-ppc-<title>/libppc_<title>.a with clang.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TITLE="${TITLE:-aw}"
JOBS="${JOBS:-2}"
BUILD="$ROOT/out/switch-ppc-$TITLE"
dos2unix -q "$ROOT/switch/cmake/"*.cmake "$ROOT/switch/ppc/CMakeLists.txt" 2>/dev/null || true
cmake -S "$ROOT/switch/ppc" -B "$BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/switch/cmake/switch-clang.cmake" \
    -DAW_NX_TITLE="$TITLE" -DAW_NX_SP_UNMARKED="${AW_NX_SP_UNMARKED:-0}"
cmake --build "$BUILD" -j "$JOBS"
ls -la "$BUILD"/libppc_"$TITLE".a
