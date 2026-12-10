#!/usr/bin/env bash
# Compile-time hints for hot recompiled functions of the campaign (ppc_aw). The code is the recompiler's own; only what
# the compiler may assume at one join changes. Idempotent; run after switch/recomp.sh (and mark_stores.sh), before
# switch/build_ppc.sh:
#   switch/tune_ppc.sh ppc_aw
#
# The script VM (sub_82442C78, Advanced Warfare's campaign: the bytecode interpreter of the game's scripts, 5% of all the
# game threads' running time on the console, 38% of the Server thread's) is one function of 14,000 instructions whose
# every opcode jumps back to one place, loc_82442D6C / loc_82442D70, with every guest register live across the join. The
# compiler gave all of them a place on the stack and moved every one of them from one slot to another each time round:
# 300 of the 330 instructions the dispatch head runs for each bytecode were such copies (aw.elf of nx-review5: 14,300
# instructions in the function, 3,578 of them loads and stores of those slots). An empty asm statement that may read and
# write memory at the two labels makes the guest registers (fields of the context) memory at the join, which is what
# they are: the function is 11,000 instructions with 29 slot loads and stores, the arithmetic of every opcode unchanged.
set -euo pipefail
mark='switch/tune_ppc.sh'
barrier='__asm__ __volatile__("" :: "r"(&ctx) : "memory"); // switch/tune_ppc.sh'
for dir in "$@"; do
    case "$(basename "$dir")" in
        ppc_aw) labels='loc_82442D6C|loc_82442D70' ;;
        *) echo "$dir: nothing tuned (the campaign's tree only)"; continue ;;
    esac
    changed=0
    for f in $(grep -lE "^($labels):$" "$dir"/ppc_recomp.*.cpp || true); do
        out="$f.tuned"
        awk -v labels="^($labels):$" -v b="$barrier" -v mark="$mark" '
            { print }
            $0 ~ labels {
                if ((getline nxt) > 0) { if (index(nxt, mark) == 0) print "\t" b; print nxt }
                else print "\t" b
            }' "$f" > "$out"
        if cmp -s "$f" "$out"; then rm -f "$out"; else mv -f "$out" "$f"; changed=$((changed + 1)); fi
    done
    echo "$dir: $changed files changed now, $(cat "$dir"/ppc_recomp.*.cpp | grep -cF "$mark") barriers in place"
done
