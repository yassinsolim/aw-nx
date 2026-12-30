#!/usr/bin/env bash
# A short sleep in the job worker's one busy loop, in the recompiled code of the campaign (ppc_aw) and of the two
# multiplayer trees (ppc_aw_mp, ppc_aw_mp_tu17). Idempotent; run after switch/recomp.sh, before switch/build_ppc.sh:
#   switch/job_nap.sh ppc_aw
#
# The engine's job worker (sub_825E1AB0; sub_8227DAA8 and sub_8227E5A0 in the multiplayer's disc and update) scans 35
# job types from the lowest that has a job waiting, a word it shares with the threads that add jobs. A type can be
# closed for now (its byte in a table is 0) with jobs waiting in it: the scan passes over it, the word keeps naming it,
# and the worker starts the scan again at once, for as long as the type stays closed. On the console's own six hardware
# threads nobody missed that one; the Switch gives a game three cores for everything, and in the campaign's Terminus
# 62% of that worker's running time, about a third of a core, was this loop.
#
# One line goes under the label the scan ends at: where the scan began at a waiting type and the word still names the
# same one, nothing ran and nothing can until another thread opens it, and mw2_job_nap (runtime/switch/job_nap.cpp,
# MW2_JOB_NAP) sleeps before the next scan. A scan that ran a job, or found the type empty, changed the word and goes
# on as it did.
#
# As with switch/tune_ppc.sh, a tree whose label is not where it was gets a warning and the exit status stays 0: the
# program is correct without the nap.
set -euo pipefail
mark='switch/job_nap.sh'
declare='extern "C" void mw2_job_nap();'
for dir in "$@"; do
    # The label, and the scan's first type and the shared word's address in the recompiler's registers there.
    case "$(basename "$dir")" in
        ppc_aw) label=loc_825E1C80 first=ctx.r27 word=ctx.r28 ;;
        ppc_aw_mp) label=loc_8227DBC8 first=r28 word=r29 ;;
        ppc_aw_mp_tu17) label=loc_8227E6DC first=r28 word=r30 ;;
        *) echo "$dir: no job nap (none for this tree)"; continue ;;
    esac
    nap="if ($first.s32 != 0 && PPC_LOAD_U32($word.u32) == $first.u32) mw2_job_nap(); // $mark"
    for f in $(grep -lE "^$label:$" "$dir"/ppc_recomp.*.cpp || true); do
        grep -qF "$mark" "$f" && continue
        awk -v label="$label:" -v nap="$nap" -v declare="$declare" '
            !declared && /^__attribute__|^PPC_/ { print declare; declared = 1 }
            { print }
            $0 == label { print "\t" nap }' "$f" > "$f.nap"
        mv -f "$f.nap" "$f"
    done
    have=$(cat "$dir"/ppc_recomp.*.cpp | grep -cF "$mark" || true)
    echo "$dir: $have job nap in place"
    [ "$have" = 1 ] || echo "switch/job_nap.sh: $(basename "$dir"): expected 1 nap, found $have: the recompiler's" \
        "output changed (the build goes on: the program is correct without it)" >&2
done
