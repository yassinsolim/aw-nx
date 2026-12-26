#!/usr/bin/env bash
# Compile-time hints for the script VM (the bytecode interpreter of the game's scripts) of the campaign (ppc_aw) and of
# the two multiplayer trees (ppc_aw_mp, ppc_aw_mp_tu17). Its share of the running time is measured for the campaign only
# (next paragraph); for multiplayer and Exo Zombies the function's share of the Server thread is NOT measured. The code
# is the recompiler's own; only what the compiler may assume at one join changes. Idempotent; run after switch/recomp.sh
# (and mark_stores.sh), before switch/build_ppc.sh:
#   switch/tune_ppc.sh ppc_aw
#
# Each tree has the number of barriers the tested disc gives (one for each label; 2, 2 and 3). When a tree ends with
# another number, the labels are not where they were, and one line on stderr says so: the tree's name, the number
# expected and the number found. That is a warning and the exit status stays 0, because the program is correct without
# the hint and both callers (switch/build.sh, switch/recomp.sh) stop at a non-zero status.
#
# The script VM (sub_82442C78, Advanced Warfare's campaign: the bytecode interpreter of the game's scripts, 5% of all the
# game threads' running time on the console, 38% of the Server thread's) is one function of 14,000 instructions whose
# every opcode jumps back to one place, loc_82442D6C / loc_82442D70, with every guest register live across the join. The
# compiler gave all of them a place on the stack and moved every one of them from one slot to another each time round:
# 300 of the 330 instructions the dispatch head runs for each bytecode were such copies (aw.elf of nx-review5: 14,300
# instructions in the function, 3,578 of them loads and stores of those slots). An empty asm statement that may read and
# write memory at the two labels makes the guest registers (fields of the context) memory at the join, which is what
# they are: the function is 11,000 instructions with 29 slot loads and stores, the arithmetic of every opcode unchanged.
#
# Multiplayer and Exo Zombies have the same interpreter (154 opcodes from 29, the same two table jumps and one setjmp),
# compiled differently in each executable: sub_82452940 of ppc_aw_mp comes back to loc_82452A78 / loc_82452A7C, and
# sub_82426910 of ppc_aw_mp_tu17 (title update 17, the tree Exo Zombies runs) to loc_82426A04 / loc_82426A08 /
# loc_82426A0C. Measured in the compiled code only (clang 18; llvm-objdump, loads and stores through sp or x29; awmp17
# built whole with and without the barriers from one tree, awmp's one file compiled alone both ways): awmp17's function
# goes from 12,904 instructions with 3,050 loads and stores of stack slots to 9,246 with 84, and what runs from the join
# to the table jump from 475 instructions, 387 of them such loads and stores, to 76 with 4; awmp's from 18,294 with
# 3,860 to 13,995 with 236, and from 622 with 546 to 67 with 2. No other function of awmp17.elf changes size. Of tu17's
# three barriers the one at loc_82426A0C does the work: the tree's file compiled alone with that barrier only gives the
# same 9,246 instructions with 84 such loads and stores, and with the other two only 12,768 with 3,057 (the review of
# pull request 28). The first two labels each run one guest instruction and fall into the third, so their barriers are
# duplicates that change nothing in the compiled code; they stay because the programs compared were built with all
# three. NOT measured: neither program has run on a console with the barriers, so the function's share of the Server
# thread and the frame rate in Zombies or multiplayer with them are not known.
set -euo pipefail
mark='switch/tune_ppc.sh'
barrier='__asm__ __volatile__("" :: "r"(&ctx) : "memory"); // switch/tune_ppc.sh'
for dir in "$@"; do
    case "$(basename "$dir")" in
        ppc_aw) labels='loc_82442D6C|loc_82442D70' want=2 ;;
        ppc_aw_mp) labels='loc_82452A78|loc_82452A7C' want=2 ;;
        ppc_aw_mp_tu17) labels='loc_82426A04|loc_82426A08|loc_82426A0C' want=3 ;;
        *) echo "$dir: nothing tuned (no hint for this tree)"; continue ;;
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
    have=$(cat "$dir"/ppc_recomp.*.cpp | grep -cF "$mark" || true)
    echo "$dir: $changed files changed now, $have barriers in place"
    if [ "$have" != "$want" ]; then
        if [ "$have" -eq 0 ]; then how='was not applied'
        elif [ "$have" -lt "$want" ]; then how='was not fully applied'
        else how='was applied in more places than expected'; fi
        echo "switch/tune_ppc.sh: $(basename "$dir"): expected $want barriers, found $have: the recompiler's output" \
            "changed and the compile-time hint $how (the build goes on: the program is correct without the hint)" >&2
    fi
done
