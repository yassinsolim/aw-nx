[![Join our Discord](https://img.shields.io/badge/Discord-join%20our%20server-5865F2?logo=discord&logoColor=white)](https://yassin.app/discord) **Help, news and testing: [join our Discord](https://yassin.app/discord).**

# aw-nx: Call of Duty: Advanced Warfare on the Nintendo Switch

> **Nintendo Switch 2 (this fork, aw-nx2):** native Switch 2 programs
> (libounce, the Switch 2 Horizon Mesa's NVK) that play under kaiHEN: a fixed
> 720p (or 1080p) with no dynamic resolution, built under Windows with no
> WSL by `switch/windows/build.ps1`, in `sdmc:/aw-nx2` and
> `sdmc:/switch/aw-nx2/aw-nx2.nro`. How it was built, the Mesa files it needs
> and what changed: [README-switch2.md](README-switch2.md).

*Call of Duty: Advanced Warfare* (Xbox 360, 2014) running natively on a modded
Nintendo Switch, recompiled from **your own discs**: the campaign, multiplayer
(the disc's and title update 17's, with the map packs) and Exo Zombies, all from
one Homebrew Menu entry. It is not an emulator: the console's code is translated
ahead of time by [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) and
compiled for the Switch, with a small runtime standing in for the Xbox 360
(Vulkan graphics through Mesa's NVK, audio, controllers). It is the Switch
sibling of the [Android port](https://github.com/yassinsolim/aw-recomp), and
plays online with it through the same relay server.

**This is a test release.** It runs well, but few people have played it yet:
read [Known limits](#known-limits) before you start, and
[report what you find](#reporting-a-problem).

> **Unofficial fan project.** Not affiliated with or endorsed by Activision,
> Microsoft or Nintendo. This repository contains no game data, no executables
> and no code made from them. You bring your own disc images; everything built
> from them stays on your own devices. **Never upload or share the programs you
> build (`aw.nro`, `awmp.nro`, `awmp17.nro`) or the game's files**: they contain
> the game.

Other games: [Advanced Warfare](https://github.com/yassinsolim/aw-recomp),
[Modern Warfare 3](https://github.com/yassinsolim/mw3-recomp),
[Modern Warfare 2](https://github.com/yassinsolim/mw2-recomp) and
[Call of Duty 4](https://github.com/yassinsolim/cod4-recomp) on Android.

## Quick start

You need a Switch running [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere),
both of your own *Advanced Warfare* discs as `.iso` files (the Game Disc and
the Install Disc), and about 12 GB free on the SD card. The game is built from
your discs once, on a PC or online.

**With a PC** (Windows with WSL, or Linux):

1. In Ubuntu 24.04 (on Windows: `wsl --install -d Ubuntu-24.04`, then open
   Ubuntu):
   ```sh
   git clone https://github.com/yassinsolim/aw-nx
   cd aw-nx
   bash switch/setup.sh --game-iso "/mnt/c/Users/you/Downloads/AW Game Disc.iso" \
                        --install-iso "/mnt/c/Users/you/Downloads/AW Install Disc.iso"
   ```
   Add `--dlc <folder>` with your title update and map packs if you have them
   ([Map packs and Exo Zombies](#map-packs-and-exo-zombies)). It installs what
   it needs, builds everything (about an hour on 8 cores) and puts the SD
   card's files in `out/sd/`.
2. Copy what is in `out/sd/` to the root of the SD card.

**Without a PC**: GitHub builds it for you in a private repository of your own,
from files the launcher prepares on the Switch. Follow
[aw-nx-builder](https://github.com/yassinsolim/aw-nx-builder): you need a phone
(or any browser), a free GitHub account and a way to copy files to and from the
SD card.

**Then, to play:** hold **R** while starting any game on the HOME menu. The
Homebrew Menu opens in that game's place; choose **Call of Duty: Advanced
Warfare**. (The Homebrew Menu from the album does not have enough memory for
the game, and the launcher says so. Starting the game's programs, `aw.nro`,
`awmp.nro` or `awmp17.nro`, straight from the album is not supported: they
stop at their start.)

The launcher's main screen has **Campaign**, **Multiplayer** (it shows which
version it starts), **Exo Zombies** (with title update 17), **Bots** (left and
right: how many), **Settings** and **Help and tools**. The first time
each level loads it compiles its shaders, which takes longer; they are kept in
`sdmc:/aw-nx/cache/`, and later loads are quick.

**To update** to a new [release](https://github.com/yassinsolim/aw-nx/releases):
its fixes are in the programs you built, so they are built again. With a PC,
`git pull` in `aw-nx`, run the same `setup.sh` command, and copy `out/sd/` to
the card again, over what is there. The recompiled game code carries a stamp of
the tools that made it, so a tree left by an older release is compiled again
(about five minutes a program) rather than linked as it is. Without a PC, run
your builder's workflow again (it builds the latest release) and copy its new
`aw-nx-sd.zip` over what is on the card. The launcher's main screen shows its
version.

## Official downloads

- The only official launcher (`aw-nx.nro`) is on this project's
  [releases page](https://github.com/yassinsolim/aw-nx/releases). It contains
  no game code.
- The game's programs are never provided: you build them from your own discs.
  Files re-uploaded elsewhere are not ours, contain the game, and we can't help
  with them.
- Help: our Discord, [yassin.app/discord](https://yassin.app/discord).
- Privacy: what goes over the network, and what never does:
  [PRIVACY.md](PRIVACY.md).

## FAQ

**Which consoles?** Any Switch that runs Atmosphère homebrew: developed and
tested on an OLED (firmware 20.4.0, Atmosphère 1.10.2, emuMMC). The V2, Lite
and OLED have the same chip and should run it the same way; the original 2017
console has an older chip and is untested.

**Which discs?** The 2014 USA/Europe *Advanced Warfare* for the Xbox 360: the
Game Disc (the campaign and multiplayer) and the Install Disc (Exo Survival's
and multiplayer's files). The build checks the executables and says so when a
disc is another version.

**Is multiplayer online?** Yes, through a relay server (by default the
project's, `mw3.yassin.app`) that the Android and PC ports use too. In the
game's **System Link** menu you see the games of everyone on it, and host or
join. **Settings, Play with** chooses Online, LAN only or no network.

**Do I need the title update or the map packs?** No. Without them you get the
campaign, the disc's multiplayer and Exo Survival. With your own title update
17 and map packs you also get the map packs' maps and Exo Zombies.

**The SD card is FAT32. Is that a problem?** Only for putting an `.iso` on it
(they are larger than 4 GB): the launcher's **Install from disc images** needs
exFAT for that. A PC build (`setup.sh`) unpacks the discs for you, and the
unpacked files are all small enough for FAT32.

**It closed, froze or looks wrong.** Start the launcher again, then **Help and
tools, Report a problem** ([Reporting a problem](#reporting-a-problem)).

## What works

| | |
| --- | --- |
| Campaign | playable; the first mission (Induction) was tested for long stretches, later missions less |
| Multiplayer, the disc's | System Link and Xbox LIVE menus on the relay, matches with bots, unlock-all |
| Multiplayer, title update 17 | with your update and packs: Atlas Gorge, Havoc, Supremacy and Reckoning's maps in Map Select |
| Exo Zombies | Outbreak, with the update and packs: the launcher's **Exo Zombies** |
| Exo Survival | in multiplayer's menu, from the Install Disc's files; less tested |
| Bots | in matches this console hosts: how many, how well they play, which team |
| Online with the Android and PC ports | the same relay server; you see and are seen by their players (same version only) |
| Audio | music, speech and effects, 5.1 mixed to stereo |
| Controllers | handheld Joy-Cons and up to four controllers; buttons by their letters (A confirms, as the prompts say), or by position in the launcher's **Buttons** setting; rumble |
| Aim assist | the game's own, as on the console: the controllers go through its gamepad aiming, with its slowdown and lock-on, kept to the console's strength at a wider field of view |
| Campaign to multiplayer | the game closes with a notice, and opening it again carries on in multiplayer |

## Performance

Measured on an OLED, handheld, 1280x720, with the default **Graphics:
Adaptive**: the 3D scene is drawn a little smaller and the sun's shadows left
out while the console is behind, and distant models switch to simpler meshes
sooner. The HUD and menus are always full resolution. These figures were
taken at raised clocks, which are now a choice of yours
([Clocks](#clocks)): "Max" is **Clocks: Nintendo's highest** (CPU 1785 / GPU
921.6 MHz) and "OC" is **Clocks: Overclock** (1963.5 / 1075.2 with
Horizon-OC). The default, the console's own clocks (CPU 1020 MHz), gives
fewer frames, as measured on 3 and 4 Dec 2026 (the same console and settings,
title update 17 and the campaign as 0.3.1 builds them, six bots in matches):
41 multiplayer matches averaged **39** (31 to 47 a match), Exo Zombies'
Outbreak **29 to 37**, the campaign's Seoul about **19 to
20** over five and six minutes and Recovery **35 to 37** over three; the menus
are at 60 and the lobby 37 to 38.

| Scene | Max, Full quality | Max, Adaptive | **OC, Adaptive** |
| --- | --- | --- | --- |
| Menus, front end, lobby | 60 | 60 | **60** |
| Multiplayer, Venus, 6 bots | 40 | 56 | **55 to 57** |
| Exo Zombies, Outbreak, round 1 | | | **54 to 58** |
| Multiplayer (update 17), Sideshow, 6 bots | | | **54.6** (its heaviest views 46) |
| Campaign, Induction's opening (the heaviest scene tested) | 28 | | **54.6** |

A wider **Field of view** costs a few frames (90: 52 to 61 on Venus).
**Frame rate limit: 30** gives an even 30 where a level is too much for 60.
The original 2017 console tops out at Nintendo's highest.

## Known limits

- **Not 60 everywhere yet.** At the console's own clocks (the default) a match
  averages about 39 frames a second, Exo Zombies 29 to 37 and the campaign's
  first level about 20 ([Performance](#performance)); the table's 54 to 58 is
  at raised clocks, which you choose. This is being worked on.
- **Start it by holding R on a game.** The album's Homebrew Menu has too little
  memory (the game needs about 3.2 GB).
- **A new player's first visit to a place** draws some surfaces a moment late
  while their shaders compile (they are compiled during the level's load
  where there is time); later visits are quick.
- **Docked play has not been tried in a dock.** With the dock's clocks set in
  the hand (CPU 1020, graphics chip 768, memory 1600 MHz) the campaign ran
  faster than in the hand (Induction's street 40 frames a second against 25,
  Atlas's funeral 53 against 48); the picture the TV gets is the 1280x720
  frame, scaled up by the console. Tell us how it goes.
- **A whole match between a Switch and an Android player is untested.** They
  see each other on the relay. Players only meet on the same multiplayer
  version (the disc's or title update 17).
- **Switching between the disc's multiplayer and title update 17's** may show
  "Your rank and unlocked items have been reset" once: the two versions keep
  their stats differently. With **Unlock everything** on (the default)
  everything stays unlocked.
- **The clocks are the console's own** unless you choose otherwise
  ([Clocks](#clocks)); if you use Horizon-OC's overclock, keep its RAM
  overclock off, which crashed the game.
- **Rarely the game closes with a graphics error** (about once in three hours
  of play in 0.3.0; the log says "the Vulkan device was lost"). The cause found,
  a multiplayer match's load, is fixed in 0.3.1, and none came in about five
  and a half hours of console play since, which does not show it gone: start
  it again; if it happens to you often, [report it](#reporting-a-problem).
- **Opening the Tesla overlay menu while the game runs** (L + D-pad down +
  right stick click unless you changed it) can end on Atmosphère's error
  screen (2168-0002, program 420000000007E51A), which needs the POWER button;
  progress since the last save is lost. The fault is in the overlay menu's
  own process, not in the game.

## Map packs and Exo Zombies

They come from your own Xbox 360, where you bought them: the title update 17
package and the map packs' packages, the files in
`Content/0000000000000000/41560914/` (folders `000B0000` and `00000002`) on the
console's drive. Copy those files into `sdmc:/aw-nx/dlc/` (a PC build does it
with `--dlc <folder>`). Title update 17 needs all six Compatibility Packs as
well, which come with the packs. **Help and tools, Report a problem** lists
what the launcher found. More: [docs/dlc.md](docs/dlc.md).

**Settings, Multiplayer version** then picks title update 17 by itself
(Automatic), or the disc's. Players on the other version cannot join your
games.

## Settings

The launcher's **Settings** (up and down choose; left, right or **A** change,
and **A** types a name or address; **B** goes back):

| Setting | |
| --- | --- |
| Player name | the name others see; the console's user name until you change it |
| Play with | Online (everyone on the relay), LAN (this network) or Off |
| Relay server, Relay password | another relay server than `mw3.yassin.app`, if you run one |
| Xbox LIVE sign-in | Automatic, Always or Never: signed in, the Xbox LIVE menu finds playlists and games on the relay |
| Accept invitations | join a host's invitation at once, or ask |
| Unlock everything | multiplayer's weapons, attachments and exo abilities from the start (on) |
| Bots, Bot difficulty, Bot teams | computer players in matches this console hosts |
| Multiplayer version | Automatic, title update 17 or the disc's |
| Field of view | multiplayer and Exo Zombies, 65 (the console's) to 120 |
| Buttons | Switch letters (A confirms, B goes back) or Xbox positions (the button where the Xbox's A is confirms) |
| Frame rate limit | 60 or 30 |
| Frame rate counter | off, or on: the frames shown in the last second, the longest of them and a graph of the last hundred, at the top left |
| Graphics | Adaptive (nearer 60) or Full quality (every pixel and shadow, 40 to 45 in a match) |
| Clocks | **Console's own** (the default: the game changes no clock), **Nintendo's highest** (CPU 1785 / GPU 921.6 / memory 1600 MHz) or **Overclock** (1963.5 / 1075.2 / 1600 with Horizon-OC) ([Clocks](#clocks)) |
| Log | the game's log in `sdmc:/aw-nx/aw.log` (on): what a bug report needs |

Anything else the runtime takes can go in `sdmc:/aw-nx/.env`, one
`MW2_NAME=value` a line ([docs/switches.md](docs/switches.md), and
[For developers](#for-developers)).

## Help and tools

- **Report a problem** writes `sdmc:/aw-nx/report.txt`: the console's model,
  firmware and Atmosphère, what is on the SD card (game, title update, packs),
  and the end of the game's log and of `exit.txt` (how the game last ended). It
  shows codes to scan for this project's issues page and the Discord.
- **Install from disc images** unpacks the `.iso` files you put in
  `sdmc:/aw-nx/` (the Game Disc into `aw-nx/game`, the Install Disc's content
  into `aw-nx/dlc`), with progress. Stopped, it carries on where it stopped
  the next time.
- **Files for the online builder** writes the executables
  [aw-nx-builder](https://github.com/yassinsolim/aw-nx-builder) needs into
  `sdmc:/aw-nx/upload/`, named as it takes them.

## Reporting a problem

1. If the game crashed or froze, start the launcher again first.
2. **Help and tools, Report a problem**.
3. Copy `sdmc:/aw-nx/report.txt` off the SD card (a card reader, or FTP), and
   [open an issue](https://github.com/yassinsolim/aw-nx/issues/new/choose) with
   it attached, or post it in the Discord's aw-nx channel.

For something you can make happen again, keep **Settings, Log** on (the
default), make it happen, then make the report.

## Troubleshooting

| What you see | What to do |
| --- | --- |
| "Too little memory" | Start it by holding **R** on a game, not from the album. |
| "... default.xex is missing" | The game's files are not in `sdmc:/aw-nx/game/`: copy `out/sd/` again, or **Install from disc images**. |
| "sdmc:/aw-nx/bin/aw.nro is missing" | The programs are not built or not copied: `setup.sh`, or the online builder's `aw-nx-sd.zip`. |
| Multiplayer says DISC, and there is no Exo Zombies | Title update 17 needs the update, all six Compatibility Packs (in `sdmc:/aw-nx/dlc/`) and `awmp17.nro`: **Report a problem** lists what is there. |
| Exo Zombies loads, then "A downloadable content package was removed or all profiles are signed out" | The updated game cannot use one of the six Compatibility Packs or the title update: the launcher's next start names what is missing or incomplete in `sdmc:/aw-nx/dlc/`. Copy that package again. |
| A level takes long to load the first time | Its shaders are being compiled; the next time is quick. |
| A and B do the opposite of what you are used to | **Settings, Buttons**: *Xbox positions* puts confirm where the Xbox's A is (the Switch's B). |
| No rumble | The game's **Options, Vibration**: a profile made before 0.2.0 has it off. |
| Slow, or hitching | **Graphics: Adaptive** and **Frame rate limit: 30** help; a [performance report](https://github.com/yassinsolim/aw-nx/issues/new?template=performance-report.yml) with **Settings, Frame rate counter** on (a photo or clip of where it drops) helps us. |
| "Device lost" or 2520-0000 with Horizon-OC | Turn its RAM overclock off ([Clocks](#overclock-with-horizon-oc)). |
| `setup.sh` stops at "Unsupported Advanced Warfare executable" | The disc image is another version, or damaged: it must be the 2014 USA/Europe Game Disc. |

## Clocks

**By default the game plays at the console's own clocks.** With **Settings,
Clocks: Console's own** (the default, `MW2_CLOCKS` unset in `.env`) the CPU
stays at the 1020 MHz every game gets, and the graphics chip and memory at
the console's own rates for handheld or docked play, for as long as you play.
Sys-clk, Horizon-OC or any other clock tool keeps whatever you set in it. The
exceptions, a few seconds at a time, are the load boost and the film boost
below, and performance mode if you choose it.

**The load boost.** While the game starts up, loads a level, plays a movie
with sound (a logo, a briefing, a cutscene, a mission's title card) or, in the
campaign, shows a cutscene that the engine draws itself (the drop pod of the
first level), it raises
the CPU to 1785 MHz, the highest rate in the console's own
tables, and
gives the console's own back half a second after, and never sooner than two
seconds from the raise. The sound can break up at 1020 MHz while a level loads,
while a movie plays and through a scripted scene, which is CPU work; play
itself stays at the console's
own. A pause menu, or a box of the game's that holds the level, over such a
scene gives the CPU back once it has stood 3 seconds, and the scene is raised
for again when it goes on. It is never Horizon-OC's overclock,
and a CPU override you set in its overlay is left as it is. The log has a line
each way (`clocks: raised for the loading screen`, `clocks: raised for an
in-engine cutscene`, `clocks: given back, play began`). It is on unless you
turn it off with `MW2_LOAD_BOOST=0` in `.env`, and
it does nothing with **Clocks: Nintendo's highest** or **Overclock** chosen:
your choice wins.

**The film boost.** While a level loads (its whole loading screen, until play
begins) or a movie with sound plays (the loading screen's, a mission's title
card, a logo, a cutscene), and only in the hand, the graphics chip and the
memory are raised as well, to 921.6 and 1600 MHz, and come back half a second
after the load or the movie ends. The game shows a movie one frame for
every two it draws, and the movie's sound comes with its frames: at the
console's own graphics clock the first loading screen draws about 52 frames a
second and the title card 18 to 37, so the films played at 26 and 9 to 18
frames a second and their sound broke off several times a second. A pause
menu, or a box of the game's that holds the level, over a film that plays
over the level (a mission's opening) gives them back once it has stood 3
seconds, with the CPU, and they go up again when the film goes on. Docked, the
console's own rates are left as they are, and docking during a movie gives
them back at once. An override you set for the GPU or the memory in
Horizon-OC's overlay is left as it is. The log says `clocks: raised for a
film` (or `for the loading screen`) and `clocks: given back, the movie ended`
(or `play began`). `MW2_FILM_BOOST=0` in `.env` turns it off;
`MW2_LOAD_BOOST=0` turns off both, and the sharper cutscene.

**The sharper cutscene.** In the campaign, while a cutscene the game draws
itself plays (Induction's drop pod, the funeral that opens Atlas), and only in
the hand, the graphics chip and the memory are raised the same way and the
game spends them on the picture. At the console's own graphics clock those
scenes are drawn at the smallest share of the game's 1024x600 scene, 58% of
its width (594x348): the close-ups look blocky. With the raise the scene is
drawn as large as a frame still fits in two of the screen's refreshes, up to
the whole 1024x600: in Induction's drop pod the whole of it for nine tenths
of the scene and 92% for the rest, at 52 frames a second against 38 without
it, the chip peaking at 48 °C against 45 to 46. It ends with the cutscene,
after 3 seconds of a pause over it and when the console is docked, as the
film boost does, and the scene goes back to its share at once. An override
you set for the GPU in Horizon-OC's overlay is left as it is, and the scene
then stays as it was. The log says `clocks: raised for a sharper cutscene`
and `renderer: a sharper cutscene`. `MW2_CUTSCENE_SHARP=0` in `.env` turns
it off.

**Performance mode** (**Settings, Performance mode: On**; `MW2_PERFORMANCE=1`
in `.env`; off unless you choose it). In the campaign, while you play in the
hand, the CPU, graphics chip and memory run at 1785, 921.6 and 1600 MHz
respectively, instead of 1020, 307.2 and 1331.2 MHz. This helps where the CPU
or GPU limits the frame rate, at the cost of more heat and battery use.
Once play is confirmed, a brief hiccup such as a checkpoint write no longer
lowers the clocks just as the game resumes. The play boost ends on a level
load, a few seconds without world frames, or after 3 seconds in the pause
menu. The usual loading and cutscene boosts still apply. HOME, docking and
exiting give back the clocks held for play immediately. Overrides you set
in Horizon-OC's overlay are left alone. The log says `clocks: raised for
performance mode` and `clocks: given back, the game is paused`
or `play stopped`.
With **Clocks: Nintendo's highest** or **Overclock**, or
`MW2_LOAD_BOOST=0`, Performance mode does nothing; multiplayer does not use it.

**Versions 0.1.0 to 0.3.0 raised the clocks by default**, without saying so
here: to CPU 1963.5 / GPU 1075.2 / memory 1600 MHz where Horizon-OC was
installed, and to 1785 / 921.6 / 1600 elsewhere. Since 0.3.1 that
happens only when you choose it. A `.env` from those versions with
`MW2_CLOCKS=stock` in it gets the console's own now as well; choose
Nintendo's highest again for 1785.

| Clocks (launcher) | `.env` | CPU / GPU / memory, MHz | |
| --- | --- | --- | --- |
| **Console's own** (default) | no `MW2_CLOCKS` line (or `console`, `0`) | 1020 / the console's handheld or docked rate / the console's | the game sets nothing in play; the CPU only in the load boost's seconds, and in the hand the GPU and memory while a movie with sound plays |
| **Handheld 384** | `MW2_CLOCKS=gpu384` | 1020 / 384 in the hand, the console's own docked / the console's | the graphics chip a quarter faster in the hand, asked of the system the same way: no overclock; somewhat shorter battery |
| **Handheld boost** | `MW2_CLOCKS=gpu460` | 1020 / 460.8 in the hand, the console's own docked / the console's | the graphics chip half as fast again in the hand, at a rate the system itself gives games that ask: no overclock and no Horizon-OC; shorter battery |
| **Nintendo's highest** | `MW2_CLOCKS=max` | 1785 / 921.6 / 1600 | the highest rates in the console's own tables: more frames, more heat, shorter battery |
| **Overclock** | `MW2_CLOCKS=oc` | 1963.5 / 1075.2 / 1600 with Horizon-OC; Nintendo's highest without it | about a tenth more frames than Nintendo's highest; needs [Horizon-OC](#overclock-with-horizon-oc) |

**Handheld 384 and Handheld boost are not overclocks.** In the hand a game
gets the graphics chip at 307.2 MHz unless it asks the system for more. The
system has settings of its own at 384 MHz and, for the games that need it, at
460.8 MHz: *The Legend of
Zelda: Breath of the Wild*, *Super Mario Odyssey* and *Mortal Kombat 11* have
run so since 2019
([Digital Foundry](https://www.digitalfoundry.net/articles/digitalfoundry-2019-nintendo-switch-boost-mode-analysis)).
With either choice the game asks the system for that setting and changes no
clock itself: the CPU stays at 1020 MHz and the memory where it is, docked
play is as it was, and no Horizon-OC, sys-clk or other tool is needed. If
you do use a clock tool and have set the graphics chip's rate in it, the
tool's rate is the one that counts. The battery runs down faster and the
console warmer than at 307.2 MHz, as in those games. By how much, and how
many frames it gives this game, has not been measured on a console yet.

With any choice but the console's own, what was there before comes back when the game
closes: the console's own clocks, or the override you had set in
Horizon-OC's overlay (a slider you move while the game plays stays yours).
The load boost's raise comes back the same way, at the end of the loading
screen or the movie, and at a close from the HOME menu, a sleep or a fault.
If the system ended the game before it could, that happens at its next
start (the game keeps `sdmc:/aw-nx/clocks.txt` while it holds the clocks).
If sys-clk has a profile for this game, leave Clocks at Console's own and put
`MW2_LOAD_BOOST=0` in `.env`: the two would both set the CPU.

### Overclock with Horizon-OC

Everything above runs without it. With
[Horizon-OC](https://github.com/Horizon-OC/Horizon-OC) (tested: 1.1.0 on
Atmosphère 1.10.2, on a V2, Lite or OLED) and **Clocks: Overclock** (or
Nintendo's highest), the game asks its `hoc-clk` sysmodule for the rates
through the same temporary override its overlay uses, and puts back the
override that was there before (none, or yours) at exit,
so Horizon-OC's own caps, thermal and power limits still apply:

1. Copy Horizon-OC's release to the SD card (`atmosphere/kips/hoc.kip`, the
   `hoc-clk` contents, `config/horizon-oc/`, the overlay).
2. Load the kip from hekate: a copy of your CFW entry in
   `bootloader/hekate_ipl.ini` with `kip1=atmosphere/kips/hoc.kip` after its
   `fss0=` line.
3. **Turn its memory overclock off**: Mariko RAM max 1600 MHz
   (`mariko_emc_max_clock=1600000`). With the loader's default 1866 MHz, or
   even with it moved to 1600 within its own tables, the GPU faulted
   mid-match (Vulkan device lost, error 2520-0000) in three of four
   full-quality matches; with it off, none in many. Set it in Horizon-OC's
   configurator. hoc-clk copies `config.ini` into the kip at boot when the
   kip's CRC32 differs from the config's `crc32`, so if you edit the file by
   hand, change both together. The game's log warns when the memory overclock
   is on.
4. In the hand, turn on the overlay's **Uncapped Clocks**: otherwise hoc-clk
   holds the GPU at the handheld cap. The log warns when that happens.

Measured on an OLED: the SoC peaked at 47 °C in a match. Battery life is
shorter than a stock game's at either rate; `MW2_POWER_LOG=<seconds>` logs
battery, charger and temperatures (every 60 s by default).

Optional as well, for 11% more of the processor at any clocks: let homebrew use
the fourth CPU core, which is otherwise the system's. Patch Atmosphère's
`hbl.nsp`, keeping the original:

```sh
python3 switch/dev/hbl_core3.py hbl.nsp hbl_core3.nsp
# sdmc:/atmosphere/hbl.nsp -> hbl.nsp.orig, hbl_core3.nsp -> sdmc:/atmosphere/hbl.nsp
```

It takes effect at the next title takeover, and the log's `switch: the process
may run on cores 0xF` line confirms it.

## For developers

How it works: the game's PowerPC executables are statically recompiled to C++
(XenonRecomp), compiled for the Switch's ARM cores and linked with a runtime
that stands in for the Xbox 360's kernel, D3D9/Xenos GPU, audio and input. It
is a fork of [aw-recomp](https://github.com/yassinsolim/aw-recomp), the Android
port, with a Horizon/libnx platform layer (`runtime/switch/`, `switch/`). Mesa's
NVK ([danfromtico/mesa-switch](https://github.com/danfromtico/mesa-switch) with
[mw2nx](https://github.com/kyokoxdev/mw2nx)'s patches) is statically linked in
as the Vulkan driver; `setup.sh` downloads it prebuilt from the
[nvk-sdk release](https://github.com/yassinsolim/aw-nx/releases/tag/nvk-sdk-1a8c1a66d6f-2),
and `--build-mesa` builds it from source (`switch/build_mesa.sh`, with
`switch/install_deps.sh`'s packages). The Switch-side approach (guest memory
window, NVK on Tegra X1) follows mw2nx.

### Building by hand

`switch/setup.sh --help` lists its options. Underneath, `switch/build.sh` runs
`switch/recomp.sh` (once), `switch/build_ppc.sh` and the CMake/Ninja build of
`switch/CMakeLists.txt`, for one program at a time:

```sh
TITLE=aw ISO="<Game Disc>.iso" NVK_SDK=out/nvk-sdk bash switch/build.sh   # out/switch-aw/aw.nro
TITLE=awmp ...                                    # the disc's multiplayer, out/switch-awmp/awmp.nro
TITLE=awmp17 DLC=<folder> ...                     # with title update 17, out/switch-awmp17/awmp17.nro
cmake -S switch/launcher -B out/switch-launcher -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
ninja -C out/switch-launcher                      # out/switch-launcher/aw-nx.nro
```

After the first build, `ninja -C out/switch-aw` rebuilds the runtime alone.

`setup.sh` compiles the recompiled code with direct calls, registers kept in
locals, the compiler's own vector operations, single precision and ThinLTO, and with what a
console counted of it where `switch/pgo/<title>.profdata` is there: the same as
`AW_NX_SP_UNMARKED=1 DIRECT=1 LOCAL=1 VECTORS=1 SINGLES=1 LTO=1 PGO=use` before
`bash switch/build.sh`, whose programs are then in
`out/switch-<title>-direct-local-vec-single-lto-pgo/`. `setup.sh --build plain` leaves
that out; `switch/build_ppc.sh` says how the counts are made.

| On the SD card | From |
| --- | --- |
| `sdmc:/switch/aw-nx/aw-nx.nro` | `out/switch-launcher/aw-nx.nro` (the Homebrew Menu's entry) |
| `sdmc:/aw-nx/bin/aw.nro`, `awmp.nro`, `awmp17.nro` | `out/switch-<title>/<title>.nro` |
| `sdmc:/aw-nx/game/` | the Game Disc's files (`python3 tools/xdvdfs.py "<Game Disc>.iso" <folder>`) |
| `sdmc:/aw-nx/dlc/` | the Install Disc's `content/` folder, the title update and the packs |
| `sdmc:/aw-nx/.env` | written by the launcher; more `MW2_...=value` lines can be added |
| `sdmc:/aw-nx/cache/` | shaders and pipelines, made by the game |

### Building for the Nintendo Switch 2

This fork (aw-nx2) also builds native Nintendo Switch 2 programs, played
under kaiHEN, with libounce (the ounce-devkit) and the Switch 2 Horizon Mesa
26.2.7 SDK's NVK, on Windows with no WSL:

```powershell
powershell -ExecutionPolicy Bypass -File switch\windows\build.ps1 `
    -GameDisc "<the Game Disc's files>" -Dlc "<Content\0000000000000000\41560914>" `
    -MesaSdk "<mesa-26.2.7-switch2-horizon-sdk>\opt\devkitpro\portlibs\switch2" `
    -Llvm "<LLVM>\bin" -CopyGame
```

It writes the SD card's files to `out\sd2`: `sdmc:/switch/aw-nx2/aw-nx2.nro`
and `sdmc:/aw-nx2/` (`bin`, `game`, `dlc`). What it needs, which Mesa files it
uses, the launcher's Switch 2 settings and what changed from the Switch build
are in **[README-switch2.md](README-switch2.md)**; the details are in
[docs/switch2.md](docs/switch2.md).

The online builder's workflow is kept in `switch/builder/` and published as
[aw-nx-builder](https://github.com/yassinsolim/aw-nx-builder). A tag
`vX.Y.Z` matching `switch/VERSION` makes a draft release of the launcher
(`.github/workflows/release.yml`; publishing it is a second step); the changes are in
[CHANGELOG.md](CHANGELOG.md).

### Runtime switches

`sdmc:/aw-nx/.env` takes one `NAME=value` per line. The full list is in
[docs/switches.md](docs/switches.md). The ones that matter most on the Switch:

| Switch | Default | |
| --- | --- | --- |
| `MW2_POST=full\|light\|off` | `light` | the title's post effects: `light` turns off depth of field, glow, lens veil, chromatic aberration and distortion |
| `MW2_NO_MSAA=0\|1` | `1` | `0` multisamples the title's MSAA surfaces |
| `MW2_SHADOWS=0\|1` | `1` | `0`: no sun shadows (~4 ms of GPU) |
| `MW2_ADAPTIVE=0\|1` | `1` | the launcher's Graphics setting: `1` (Adaptive) draws the scene smaller under load, lets the shadows go and sets `MW2_LOD_BIAS=4`; `0` (Full) keeps all three |
| `MW2_LOD_BIAS=<1 to 8>` | `4` with Adaptive | how many times nearer than on the console models change to their coarser meshes; never draws fewer models |
| `MW2_SCENE_SHARE=<percent>` | | a fixed smaller 3D scene, HUD and text stay sharp |
| `MW2_FPS_LIMIT=30` | 60 | an even 30 fps |
| `MW2_FOV=<degrees>` | | multiplayer's field of view (the launcher's setting) |
| `MW2_CLOCKS=console\|gpu384\|gpu460\|max\|oc` | unset: the console's own | the launcher's Clocks setting ([Clocks](#clocks)). Unset, `console` or `0` (or anything else): the game changes no clock in play (the load boost, the film boost and the sharper cutscene, below, are the exceptions). `gpu384` and `gpu460`: the two handheld boosts, the graphics chip at 384 or 460.8 MHz in the hand, asked of the system; the game changes no clock with them either. `max`: Nintendo's highest, CPU 1785 / GPU 921.6 / memory 1600 MHz. `oc`: CPU 1963.5 / GPU 1075.2 / memory 1600 asked of Horizon-OC's hoc-clk, Nintendo's highest without it. Versions 0.1.0 to 0.3.0 overclocked when it was unset. The console's own are put back at exit |
| `MW2_LOAD_BOOST=0\|1` | unset: on | with the console's own clocks, the CPU is raised to 1785 MHz while the game starts up, loads a level, plays a movie or, in the campaign, shows a cutscene the engine draws itself, and the console's own comes back after ([Clocks](#clocks)). `0` turns it off, and the film boost and the sharper cutscene with it. `MW2_CLOCKS=max` or `oc` chosen: it does nothing |
| `MW2_FILM_BOOST=0\|1` | unset: on | where the load boost runs, in the hand: the GPU and memory are raised to 921.6 and 1600 MHz as well while a level loads or a movie with sound plays, and the console's own come back after; never docked ([Clocks](#clocks)). `0` turns it off |
| `MW2_CUTSCENE_SHARP=0\|1` | unset: on | the campaign, where the load boost runs, in the hand: while a cutscene the engine draws itself plays, the GPU and memory are raised as for a movie and the scene is drawn larger than the 58% of 1024x600 those scenes fall to, up to the whole of it, as far as a frame fits two of the screen's refreshes; the console's own come back after; never docked ([Clocks](#clocks)). `0` turns it off |
| `MW2_PERFORMANCE=0\|1` | unset: off | the launcher's Performance mode. In handheld campaign play, hold CPU / GPU / memory at 1785 / 921.6 / 1600 MHz for faster frames, at the cost of heat and battery life. The play boost ends at a load, after sustained pause or inactivity, at HOME, when docked and at exit ([Clocks](#clocks)). `1` turns it on |
| `MW2_CPU_MHZ`, `MW2_GPU_MHZ`, `MW2_EMC_MHZ` | | with `max` or `oc` only: a rate of one's own for one clock |
| `MW2_LOG_FILE=sdmc:/aw-nx/aw.log` | set by the launcher's Log | the runtime's log |

### Where the frame time goes

By the size of the frame (OC, adaptive): about 56 fps at 1,000 draws, 53.5 at
1,500 and 50.5 at 2,000; Sideshow's 2,500 to 3,000-draw views are 36 to 44.
Where the remaining time goes:

- Multiplayer's heaviest views (1,500 to 2,000 draws) are limited by the
  renderer's thread, 17 to 20 ms a frame, with the GPU at 14.5 to 16 ms.
- The campaign is limited by the GPU, about 20 ms a frame even at the smallest
  scene: the scene's passes are 11 to 16 ms of it, the full-size post and HUD
  passes about 3. Sideshow is limited by both, 22 to 25 ms each.

How it got there, from 10 fps in the first level at the start of the Switch
work: NVIDIA's shader layout (uniform blocks and texel buffers) in place of the
Adreno/Mali one (106 to 44 ms of GPU a frame), the post effects below (13% of
the GPU's frame), NEON index encoding, the write watch kept by the recompiled
code's own stores (vertex copies and texture hashing went from 14 to 19 ms of
the renderer's thread to almost nothing; see [Notes](#notes-for-other-nvkhorizon-ports)),
D3D's GPU waits sleeping instead of spinning, the adaptive scene, models'
coarser meshes nearer (the campaign's opening 44.7 to 49.5 fps on the same
views), pipelines compiled off the render thread and cached, and the clocks.

What the defaults trade: `MW2_POST=light` turns off depth of field, glow
(bloom), lens veil, chromatic aberration and distortion. The title's 2x/4x MSAA
surfaces are drawn at one sample (`MW2_NO_MSAA=1`). With Adaptive, models
change to their coarser meshes 4 times nearer than on the console
(`MW2_LOD_BIAS=4`); where a model stops being drawn at all stays the console's,
so nothing disappears sooner and a match is the same on every device.
`MW2_POST=full`, `MW2_NO_MSAA=0` and `MW2_LOD_BIAS=1` give them back; the
launcher's Graphics setting of **Full** keeps the whole scene, the shadows and
the console's meshes.

### Development loop (`switch/dev/`)

| Tool | What it does |
| --- | --- |
| `nxdev/` | Switch NRO: disables sleep and serves a small TCP file/launch protocol on port 5555 (LIST/GET/PUT/DEL/MKDIR/MOVE/LAUNCH/REBOOT), with a heartbeat on screen. |
| `nxdev.py` | PC client: `info`, `ls`, `put`, `puttree`, `get`, `cat`, `rm`, `mkdir`, `mv`, `launch`, `reboot`. |
| `stage.py` | Pushes a folder to the SD card through nxdev, resumably. |
| `bot.py` | sys-botbase client (TCP 6000): screenshots and button presses. |
| `recover.py` | Hands-free recovery after a run: HOME menu, close the title, hbmenu by title takeover, nxdev back by nxlink, every step checked against a screenshot. The tile it takes over is found by its picture in HOME's row (`ref/home_tiles.json`; `--save-ref NAME --host` adds a game), never by counting button presses, so it does not matter how many tiles HOME has or in what order. `--dry-run` only says which buttons it would press; `--home` only moves the selection. |
| `hbl_core3.py` | Patches `hbl.nsp`'s NPDM so homebrew may use core 3 (see [Overclock with Horizon-OC](#overclock-with-horizon-oc)). |

A test cycle writes `.env`, pushes the NRO if it changed, launches, drives the
game with sys-botbase, records the screen with SysDVR (RTSP), recovers, and
fetches `aw.log`, `exit.txt`, `crash.txt` and `profile.txt`. Atmosphere's crash
reports are diffed before and after.

Diagnostics on the Switch (all in [docs/switches.md](docs/switches.md)):

- `MW2_REPORT=1 MW2_REPORT_SECONDS=1`: a line a second with frames, GPU time
  (from NVK timestamps), the renderer thread's time and what it waited on,
  draws, and bytes copied.
- `MW2_HEARTBEAT=<ms>`: fps lines, and a `STALL` report with every thread's
  stack when nothing is presented.
- `MW2_PROFILE=<ms>`: samples every registered thread into `profile.txt`, which
  `tools/switch_profile.py` symbolises.
- `MW2_TIME_PASSES=<frames>`: GPU time per render pass.
- `MW2_SHADER_STATS=1`: NVK's per-shader instruction and register counts.
- Exits, aborts and faults leave `sdmc:/aw-nx/exit.txt` / `crash.txt` with a
  backtrace.

### Notes for other NVK/Horizon ports

- NVK on the Switch reported `timestampPeriod` in the wrong unit, so GPU timings
  read low. The runtime corrects for it (`runtime/gpu/vulkan/gpu_time.cpp`).
- Shader layout defaults tuned for Adreno/Mali (constants fetched per pixel from
  a storage buffer) cost NVK more than half its frame. Uniform blocks for pixel
  constants and texel buffers for vertex data took the first level from 106 to
  44 ms of GPU.
- Horizon has no way to make the guest's memory views (`svcMapProcessMemory`,
  SharedCode) read-only again, so the write watch cannot use page protection.
  The recompiled code's stores keep it instead: every store clears a byte for
  its 4 KB page in a table (`runtime/mmio_hook.h`), and the renderer re-reads
  only the pages written since it last looked. The scalar stores do this
  through `mmio_hook.h` at compile time. The vector stores, reservations and
  `dcbz` must be rewritten in the generated sources by `switch/mark_stores.sh`
  (`switch/recomp.sh` runs it). A library built from sources it has not been
  through does not link: it would draw vertex and UI data the watch never saw
  change, which shows as garbage text and stretched triangles. The 512 MB
  shadow of guest memory is not allocated (`MW2_NO_SHADOW=1`): with it, the
  first level ran the 3.2 GB heap out a few minutes in.
- D3D's waits on the GPU spin on the title's own thread. On four cores that
  took time from the renderer, so they sleep until progress instead
  (`MW2_WAIT_SLEEP`, a per-title hook).
- Writing to the SD card is slow in small pieces: stdio's buffer is a few KB,
  and the 2 MB shader list took 8 s to write in thousands of `fwrite`s. It now
  takes about 0.1 s as one. The game holds the HOME menu's close
  (`appletLockExit`) for its caches to be written, and the system kills it
  15 s on: the close writes the shader list, the pipeline cache and the end
  reports and ends the process without destroying anything
  (`crash::RequestClose`). The driver's 140 MB pipeline cache is written only
  once it has grown by 8 MB, or as the game closes: in 4 MB pieces to a
  `.partial` beside it that takes the file's place once all of it is on the
  card, in the first 10 of those 15 s or not at all, and the log says which
  (`runtime/gpu/vulkan/cache_file.h`).
- The heartbeat (`MW2_HEARTBEAT`) logs the heap's free megabytes; the process
  takes all its memory at the start, so that is the figure to watch.
- libnx has no `pthread_detach`. `runtime/switch/posix_switch.c` supplies one
  that frees finished threads' stacks, and `StartThread` collects them before
  it asks for a new 8 MB stack.

## Credits

[aw-recomp](https://github.com/yassinsolim/aw-recomp) and the recompilation
projects it builds on (see its [credits](https://github.com/yassinsolim/aw-recomp#credits)),
[mw2nx](https://github.com/kyokoxdev/mw2nx) by kyokoxdev (the Switch approach
and the Mesa patches in `switch/patches/`),
[danfromtico/mesa-switch](https://github.com/danfromtico/mesa-switch) (NVK on
Horizon), [XenonRecomp](https://github.com/hedge-dev/XenonRecomp),
[devkitPro and libnx](https://github.com/switchbrew/libnx),
[Atmosphère](https://github.com/Atmosphere-NX/Atmosphere),
[Horizon-OC](https://github.com/Horizon-OC/Horizon-OC),
[sys-botbase](https://github.com/olliz0r/sys-botbase),
[SysDVR](https://github.com/exelix11/SysDVR) and
[QR Code generator](https://github.com/nayuki/QR-Code-generator) by Project
Nayuki. The licences: [THIRD_PARTY.md](THIRD_PARTY.md).

## Licence

The code in this repository is licensed under the
[GNU General Public License v3.0](LICENSE), as the projects it derives from
are. Third-party components keep their own licences
([THIRD_PARTY.md](THIRD_PARTY.md)).

## Disclaimer

This is an unofficial fan project. It is not affiliated with, endorsed by or
sponsored by Activision, Sledgehammer Games, High Moon Studios, Microsoft or
Nintendo. *Call of Duty* and *Call of Duty: Advanced Warfare* are trademarks of
Activision Publishing, Inc.; *Xbox 360* and *Xbox LIVE* are trademarks of
Microsoft; *Nintendo Switch* is a trademark of Nintendo. No game content is
distributed here: you need your own legally obtained copy of the game, and what
you build from it is for your own use only.
