#!/bin/bash
# aw-nx (2026-12-01): builds and runs tools/test_aw_skin.cpp (WSL or Linux): AArch64 with the Switch build's
# definitions under qemu-user, and x86-64. The tree is where this script is; GCC 13 refuses the attribute in front of
# the pch's two inline asm statements, so a copy of the pch without it goes first in the include path.
#   tools/test_aw_skin.sh [calls] [seed]
T=$(cd "$(dirname "$0")/.." && pwd); W=${TMPDIR:-/tmp}/aw_skin_test; mkdir -p $W
sed 's/ \[\[unlikely\]\] __asm__/ __asm__/' $T/app/generated/renut_pch.h > $W/renut_pch.h
DEFS="-DBANJO_RENUT_RENDERER=1 -DKATAMARI_BUILTIN_CONFIG=1 -DKATAMARI_RENUT_HOOKS=1 -DRENUT_DIAG_CENSUS_OFF -DREX_CARD_VIEWS_ONLY -DREX_FPCR_ONE_MODE -DREX_VECTOR_LOCALS_BY_VALUE -DREX_VMX_FAST_ESTIMATES -DREX_VMX_FUSED_MADD -DSPDLOG_COMPILED_LIB -DSPDLOG_FMT_EXTERNAL -DBANJO_HOT_GUARD_FORMS=0 -DBANJO_HOT_IN_PLACE=1 -DSASRT_HOT_CARD_RUNS -D_GNU_SOURCE -DNDEBUG"
INCS="-I$W -I$T/app -I$T/app/src -I$T/app/generated -I$T/sdk/src/core -I$T/sdk/include -I$T/sdk/thirdparty/simde -I$T/sdk/thirdparty/simde/simde -I$T/sdk/thirdparty/fmt/include -I$T/sdk/thirdparty/spdlog/include -I$T/sdk/thirdparty/tomlplusplus/include ${AW_SKIN_INCS}"
OPT="-O2 -std=gnu++23 -ffp-contract=off -fno-strict-aliasing -fno-math-errno -w"
aarch64-linux-gnu-g++ $DEFS $INCS $OPT -march=armv8-a+crc+crypto -static $T/tools/test_aw_skin.cpp -o $W/test_aw_skin_a64 2> $W/a64.err || { grep -m12 -E "error|undefined" $W/a64.err; exit 1; }
qemu-aarch64-static $W/test_aw_skin_a64 $T/out/renut_image.bin "$@"; echo "aarch64 exit $?"
g++ $DEFS $INCS $OPT -msse4.1 $T/tools/test_aw_skin.cpp -o $W/test_aw_skin_x64 2> $W/x64.err || { grep -m12 -E "error|undefined" $W/x64.err; exit 1; }
$W/test_aw_skin_x64 $T/out/renut_image.bin "$@"; echo "x86-64 exit $?"
