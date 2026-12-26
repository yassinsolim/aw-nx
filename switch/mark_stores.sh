#!/usr/bin/env bash
# The guest's stores keep the Switch's memory watch (runtime/mmio_hook.h,
# gpu/memory_watch.cpp): the ones XenonRecomp writes as plain calls -- stvx
# and its kind, stwcx./stdcx. and dcbz -- are made to go through its macros,
# as the stores it writes as PPC_STORE_* already do.
#
# And every address it writes as a plain expression from the guest's base
# starts from PPC_GB instead, and the loads and stores at an offset from r1
# are PPC_SP_*: on the Switch 2, which has no second view of the physical
# bank, PPC_GB and the other macros fold the 0xC0000000 window onto the
# 0xA0000000 one, and the stack's accesses are spared that. Everywhere else
# PPC_GB is the base and PPC_SP_* are the plain macros (the Switch's stores
# among them lose their mark in a build with AW_NX_SP_UNMARKED). Idempotent.
#   switch/mark_stores.sh ppc_aw [ppc_aw_mp ...]
set -euo pipefail
unmarked='simde_mm_store_si128\(\(simde__m128i\*\)\(base|__sync_bool_compare_and_swap\(reinterpret_cast<uint(32|64)_t\*>\(base|(^|[^A-Za-z_0-9:])memset\(base'
unfolded='\(base \+ |PPC_ZERO\(base \+ |(^|[^A-Za-z_0-9])PPC_(LOAD|STORE)_U(8|16|32|64)\((ctx\.)?r1\.u32'
for dir in "$@"; do
    # Only the files with something still to change: sed -i on the rest would
    # change nothing but their times, and build_ppc.sh would compile them all.
    mapfile -t files < <(grep -lE "$unmarked|$unfolded" "$dir"/ppc_recomp.*.cpp || true)
    if ((${#files[@]})); then
        sed -i -E \
            -e 's/simde_mm_store_si128\(\(simde__m128i\*\)\(base \+ /PPC_STORE_V128((simde__m128i*)(base + /g' \
            -e 's/__sync_bool_compare_and_swap\(reinterpret_cast<uint(32|64)_t\*>\(base \+ /PPC_CAS_U\1(reinterpret_cast<uint\1_t*>(base + /g' \
            -e 's/(^|[^A-Za-z_0-9:])memset\(base \+ /\1PPC_ZERO(base + /g' \
            -e 's/\(base \+ /(PPC_GB + /g' \
            -e 's/(^|[^A-Za-z_0-9])PPC_(LOAD|STORE)_U(8|16|32|64)\(((ctx\.)?r1\.u32)/\1PPC_SP_\2_U\3(\4/g' \
            "${files[@]}"
    fi
    left=$(cat "$dir"/ppc_recomp.*.cpp | grep -cE "$unmarked" || true)
    raw=$(cat "$dir"/ppc_recomp.*.cpp | grep -E 'base \+' | grep -cvE 'PPC_GB \+' || true)
    echo "$dir: ${#files[@]} files changed now, $(cat "$dir"/ppc_recomp.*.cpp | grep -cE 'PPC_STORE_V128|PPC_CAS_U|PPC_ZERO') lines through the store macros, $left left; $(cat "$dir"/ppc_recomp.*.cpp | grep -c 'PPC_GB +') through PPC_GB, $(cat "$dir"/ppc_recomp.*.cpp | grep -c 'PPC_SP_') stack accesses, $raw lines still from the plain base"
    # What the Switch runtime links against (gpu/memory_watch.cpp): a library
    # built from sources this has not been through fails to link rather than
    # drawing from memory the watch never saw written.
    marker="$dir/ppc_stores_marked.cpp"
    [[ -f "$marker" ]] || printf '%s\n' \
        '// Written by switch/mark_stores.sh: these stores keep the Switch'"'"'s memory watch.' \
        'extern "C" const int mw2_ppc_stores_marked = 1;' > "$marker"
    # And the Switch 2's (runtime/switch/guest_memory_switch.cpp): defined only
    # when the library is built for it, where mmio_hook.h folds the addresses.
    marker="$dir/ppc_guest_folded.cpp"
    [[ -f "$marker" ]] || printf '%s\n' \
        '// Written by switch/mark_stores.sh: these sources reach guest memory through PPC_GB and PPC_SP_*,' \
        '// which fold the 0xC0000000 window onto 0xA0000000 on the Switch 2 (runtime/mmio_hook.h).' \
        '#if defined(__SWITCH2__)' \
        'extern "C" const int mw2_ppc_aperture_folded = 1;' \
        '#endif' > "$marker"
done
