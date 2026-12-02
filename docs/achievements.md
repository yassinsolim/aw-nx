# Achievements

Advanced Warfare's 50 achievements (1000 gamerscore) are kept on the SD card.
There is no Xbox LIVE to keep them, so the game's call to say one was earned is
answered by the runtime, which writes it down, and the game shows a popup.

## What the title does, and what the runtime does

The title calls `XUserWriteAchievements`. It reaches XAM as the XGI app's
message `0x000B0008`, never as an import of its own; the buffer is
`{ count, list }` and each entry is `{ user index, achievement id }`
(`runtime/kernel/xam.cpp`, `XgiUserWriteAchievements`). The runtime then:

1. records the id once, with when, in `achievements/<TitleID>.toml`, written
   whole before the title is told (`runtime/achievement_store.cpp`, on
   `kernel::WriteFileAtomically`), so a run lost the moment after keeps it;
2. logs `achievement: <id> <name> <G>G unlocked`, or
   `achievement: <id> already earned` for one it has;
3. shows the popup (below).

An id that is not one of the title's 50 is logged and not recorded.

## The files

In the port's folder, `sdmc:/aw-nx/achievements/` (or
`sdmc:/switch/aw-nx/achievements/` where the folder is kept beside the
`.nro`, as everything else of the port's is: `runtime/switch/home.h`). The game's
own files are in that folder's `game/`; the achievements are kept beside it.
This is the form [PortZone](https://github.com/JohnUzoka/portzone-nx/blob/main/docs/portzone-json.md)
lists a port's achievements from, which is rexglue's:

| File | What |
|---|---|
| `41560914.toml` | what has been earned: an `[unlocked.<id>]` table for each, with `filetime`, a Windows FILETIME |
| `names.toml` | every achievement: `title_id`, then an `[[achievements]]` table with `id`, `gamerscore`, `flags`, `icon` and `label_<language>`, `description_<language>`, `locked_<language>` for each language the game has |
| `<id>.png` | each achievement's picture |

`names.toml` and the pictures are written at each start from the game's own
executable's SPA, the XDBF resource named after its title ID in the XEX header
(`kernel::Spa`, `runtime/xdbf.h`), and only where they differ from what is
there. Nothing of the game's is in this repository: they are read from your own
disc's executable on your own console. AW's SPA has eight languages: English,
German, French, Spanish, Italian, Portuguese, Polish and Russian.

## The popup

At the top middle of the game's picture, 250 ms fade in, 4 s, 500 ms fade out,
one at a time in the order they came. It is drawn by the presenter in a render
pass of its own over the finished frame (`runtime/gpu/vulkan/toast_draw.cpp`),
so it is part of the picture and takes no input. Its text is made on the CPU
(`runtime/toast_compose.cpp`) with the console's shared system fonts
(`runtime/switch/shared_font.h`: libnx's `pl` service) through stb_truetype
(`third_party/stb`): the standard font for the Latin, Greek, Cyrillic and
Japanese letters, with the Chinese and Korean fonts after it (the one of the
run's `MW2_LANGUAGE` first). The standard font is what the popup was seen drawn with on a Switch
(English); its coverage of the other seven languages' letters is not yet seen there. A letter no font has is drawn as `?`; the console has no Arabic
face and no text shaping, which AW does not need. The header ("Achievement
unlocked") is in the run's language (`MW2_LANGUAGE`, English by default) and the
line under it is the achievement's name there.

The desktop build draws the same popup with the system's own fonts.

## Trying it

`MW2_CONSOLE="60:achievement 192"` records achievement 192 (Seoul Mates) 60 seconds
into the run: the runtime sends XAM the message the title sends
(`XMsgStartIORequest`, app 0xFB, `0x000B0008`, `{ 1, list }`, `{ 0, 192 }`), so
the same handler, files, log line and popup run, without playing to one. It is
the runtime's own console line; the title never sees it, so the title's own
call (`XUserWriteAchievements`, read in its code) is not what runs.

## Seen on a Switch

With `MW2_CONSOLE="40:set ui_autoContinue 1;42:devmap seoul;100:achievement 194;130:achievement 195"`
in the campaign's Induction: `names.toml` and the 50 pictures were written to
`sdmc:/aw-nx/achievements/` at the start (and "as it was" at the next start),
the log has `achievement: 194 Welcome to Atlas 25G unlocked`, `toast: the console's
shared font 0 is read` and `a popup of 318x60 is shown`, the screen showed the
popup ("Achievement unlocked", "10G - Deadeye") over the game's picture, and
`41560914.toml` held `[unlocked.192]`, `[unlocked.194]` and `[unlocked.195]`,
with the previous file kept as `41560914.toml.bak`. The title's own call was not
the one that ran.

## Tests

`tests/achievements_test.cpp` (the `achievements` ctest): the XDBF reader on a
made-up XDBF and on every truncation of it, the XEX resource table, the unlock
file (once only, on disk before `Add` returns, read back, `.bak` when the file
is lost), `names.toml`'s text and the popup's queue and fade.
