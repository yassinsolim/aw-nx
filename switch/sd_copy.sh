#!/usr/bin/env bash
# sd_copy.sh <file> <folder>: <file> into <folder>, under its own name, unless
# a whole copy is there already (switch/setup.sh, for your title update and
# packs). A file of that name with another size is a copy a run left short --
# the card filled up, the reader was unplugged, the run was stopped -- and is
# written again: the launcher does not count a package cut short, and the game
# refuses it ("is incomplete"), so keeping it would leave the pack missing
# however often the setup is run.
set -euo pipefail
source="$1" folder="$2"
target="$folder/$(basename "$source")"
if [ -f "$target" ] && [ "$(stat -c %s "$target")" = "$(stat -c %s "$source")" ]; then
    exit 0
fi
cp "$source" "$target"
