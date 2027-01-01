# v0.3.7: release notes, draft

Not released. `release.yml` takes a release's notes from its version's section
of [CHANGELOG.md](../../CHANGELOG.md); the text below is the short form to go
above it. The steps and what is still to be seen on a console are at the end.

## The notes

**Faster at the Switch's own clocks, on three cores.** Nothing is overclocked
and the system's core is left alone (processor 1020 MHz, graphics 307 MHz,
memory 1331 MHz). Measured on a Switch OLED, standing still at each scene's
first view without bots, against the code before it on the same three cores
(#45):

| Scene | Before | v0.3.7 |
|---|---|---|
| Terrace | 29 fps | 46 fps |
| Sideshow | 45 fps | 60 fps |
| Exo Zombies | 28 to 32 fps | 46 fps |
| Terminus, the whole ride | 17 to 19 fps | 32 to 33 fps |
| Terminus, its heaviest stretch | 14 fps | 24 fps |

60 fps is **not** reached in Terrace, Exo Zombies or Terminus, and a match is
heavier than standing still: Sideshow with six bots and its open view runs at
33.

What you may see: a map's small fixed models far off are left out and come in
as you near them (`MW2_SMALL_MODELS=0` draws them all), and a surface may
sharpen a frame later (`MW2_STREAM_EVERY=1`).

**Less waking between the renderer's threads.** They sleep by Horizon's own
call and are woken once, for what they wait for. *(Not in the figures above;
not measured on a console.)*

**Exo Zombies that cannot start says why** (#47). With a Compatibility Pack
missing or damaged it stays in the launcher and names the package, instead of
opening the campaign, from a forwarder too.

**A long line in `.env` stays one line** (#49). A value of more than 1,023
characters was cut in two when the launcher saved its settings. The launcher's
own `AWNX_FOV` and `AWNX_LOG` are in [switches.md](../switches.md).

**For those who build it.** On Android and the desktop a stall report no longer
runs a backtrace inside another thread's signal handler, which could hang the
game (#46; the Switch never did). The package reader and the device report have
tests (#50).

**Updating.** Copy the new `aw-nx.nro` and build the game's programs again with
`switch/setup.sh`: the frame rates are in the programs, not in the launcher. In
a folder set up before, delete `out/nvk-sdk` first, so that the new graphics
driver (`nvk-sdk-1a8c1a66d6f-2`) is downloaded; with the old one the game runs
without two of the changes.

## Still to be seen on a console

Everything since #45 is tested on a PC and built for the Switch only.

- [ ] Terrace, Exo Zombies and Terminus each start, play and close to HOME, at
      stock clocks on cores 0 to 2. A wake lost between the renderer's threads
      would show as a picture that stands still: the hang report then names
      `segment gate`, `asleep` or `waiting for the recorder`.
- [ ] Terrace, Exo Zombies and Terminus against `bca6f94c`, launches taken in
      turn: fps, 1% low, the renderer's thread in ms. The change cannot be
      switched off, so it takes two builds.
- [ ] `MW2_PLAY_TURN=45` with `MW2_PLAY_ARMS=wide,wide+short` in Terminus and
      Terrace. A gain makes `MW2_WATCH_SHORT=1` the default
      (`horizon::ApplyDefaults`); none, and it goes.
- [ ] Exo Zombies with a Compatibility Pack taken away stays in the launcher
      and names it, from the launcher and from a forwarder (#47).

## The release

1. `CHANGELOG.md`: `## Unreleased` becomes `## 0.3.7`, with the notes above
   first and the measured figures in place of "not measured".
2. `switch/VERSION`: `0.3.7`.
3. The tag `v0.3.7` on `main` makes a draft release. Publishing it is by hand.
4. Delete this file.
