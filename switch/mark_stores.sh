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
# PPC_GB is the base and PPC_SP_* are the plain macros.
#
# The frame's chain is a stack store too: stwu r1,-N(r1) and stwux r1,r1,rX
# write the caller's r1 at the new one, through `ea`, and that store is named
# PPC_SP_STORE_U32 like the others. A build with MW2_STACK_UNMARKED leaves the
# watch alone in all of them (runtime/mmio_hook.h says why it may). Idempotent.
#   switch/mark_stores.sh ppc_aw [ppc_aw_mp ...]
set -euo pipefail
unmarked='simde_mm_store_si128\(\(simde__m128i\*\)\(base|__sync_bool_compare_and_swap\(reinterpret_cast<uint(32|64)_t\*>\(base|(^|[^A-Za-z_0-9:])memset\(base'
unfolded='\(base \+ |PPC_ZERO\(base \+ |(^|[^A-Za-z_0-9])PPC_(LOAD|STORE)_U(8|16|32|64)\((ctx\.)?r1\.u32'
chain='^	PPC_STORE_U32\(ea, ctx\.r1\.u32\);'
for dir in "$@"; do
    # Only the files with something still to change are looked at, and only
    # the ones a rule did change are written: a file written again with what
    # it had would be compiled again by build_ppc.sh for nothing.
    mapfile -t files < <(grep -lE "$unmarked|$unfolded|$chain" "$dir"/ppc_recomp.*.cpp || true)
    changed=0
    if ((${#files[@]})); then
        for file in "${files[@]}"; do
            # The chain first: `n` prints the line that sets ea and takes the
            # next, which the commands after it then see like any other line.
            sed -E \
                -e '/^\tea = (-?[0-9]+ \+ ctx\.r1\.u32|ctx\.r1\.u32 \+ (ctx\.)?r[0-9]+\.u32);$/{n;s/^\tPPC_STORE_U32\(ea, ctx\.r1\.u32\);$/\tPPC_SP_STORE_U32(ea, ctx.r1.u32);/}' \
                -e 's/simde_mm_store_si128\(\(simde__m128i\*\)\(base \+ /PPC_STORE_V128((simde__m128i*)(base + /g' \
                -e 's/__sync_bool_compare_and_swap\(reinterpret_cast<uint(32|64)_t\*>\(base \+ /PPC_CAS_U\1(reinterpret_cast<uint\1_t*>(base + /g' \
                -e 's/(^|[^A-Za-z_0-9:])memset\(base \+ /\1PPC_ZERO(base + /g' \
                -e 's/\(base \+ /(PPC_GB + /g' \
                -e 's/(^|[^A-Za-z_0-9])PPC_(LOAD|STORE)_U(8|16|32|64)\(((ctx\.)?r1\.u32)/\1PPC_SP_\2_U\3(\4/g' \
                "$file" > "$file.marking"
            if cmp -s "$file" "$file.marking"; then
                rm -f "$file.marking"
            else
                mv -f "$file.marking" "$file"
                changed=$((changed + 1))
            fi
        done
    fi
    left=$(cat "$dir"/ppc_recomp.*.cpp | grep -cE "$unmarked" || true)
    raw=$(cat "$dir"/ppc_recomp.*.cpp | grep -E 'base \+' | grep -cvE 'PPC_GB \+' || true)
    # A chain store this did not name: written through an ea that is not r1's.
    unchained=$(cat "$dir"/ppc_recomp.*.cpp | grep -cE "$chain" || true)
    echo "$dir: $changed files changed now, $(cat "$dir"/ppc_recomp.*.cpp | grep -cE 'PPC_STORE_V128|PPC_CAS_U|PPC_ZERO') lines through the store macros, $left left; $(cat "$dir"/ppc_recomp.*.cpp | grep -c 'PPC_GB +') through PPC_GB, $(cat "$dir"/ppc_recomp.*.cpp | grep -c 'PPC_SP_') stack accesses ($(cat "$dir"/ppc_recomp.*.cpp | grep -c 'PPC_SP_STORE_U32(ea, ctx.r1.u32);') of them the frame's chain, $unchained left), $raw lines still from the plain base"
    # What the Switch runtime links against (gpu/memory_watch.cpp): a library
    # built from sources this has not been through fails to link rather than
    # drawing from memory the watch never saw written. Its value is the form
    # the library was built in, for the log; a tree marked before that said 1.
    marker="$dir/ppc_stores_marked.cpp"
    marked=$(printf '%s\n' \
        '// Written by switch/mark_stores.sh: these stores keep the Switch'"'"'s memory watch, and the value' \
        '// says in which form the library was built (runtime/mmio_hook.h, MW2_PPC_MEMORY_FORM).' \
        '#if defined(MW2_PPC_MEMORY_FORM)' \
        'extern "C" const int mw2_ppc_stores_marked = MW2_PPC_MEMORY_FORM;' \
        '#else' \
        'extern "C" const int mw2_ppc_stores_marked = 1;' \
        '#endif')
    [[ -f "$marker" && "$(cat "$marker")" == "$marked" ]] || printf '%s\n' "$marked" > "$marker"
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
