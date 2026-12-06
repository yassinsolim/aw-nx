# Campaign to multiplayer and back, on the Switch

The campaign and the multiplayer are two programs (`aw.nro`, and `awmp.nro` or
`awmp17.nro`), as on the original console, where the title goes from one to the
other with `XamLoaderLaunchTitle`. Choosing **Multiplayer** in the campaign's
menu (or **Campaign** in the multiplayer's) ends the running program and starts
the other.

**Status: written before a console ran it** (0.3.2, unreleased). What was
checked on a PC, and what was not, is in the branch's `DESIGN.md` section 9.

## From a tile on the HOME menu: by itself

Made with sphaira's **Install Forwarder** on `sdmc:/switch/aw-nx/aw-nx.nro`
(or the HOME tile of the `nx-home-tile` work). The tile's application runs the
launcher, which runs the program.

1. The title asks for the other executable. The program writes what the
   launcher needs (`next.txt`, and the 1000 bytes the title leaves for it,
   `launchdata.bin`), stops drawing, gives the clocks back, and asks the system
   to restart the application (`appletRestartProgram`).
2. The console ends the process and starts the tile's application again: a new
   process, with all the memory.
3. The tile's loader starts the launcher, which finds `next.txt` less than a
   minute old and starts the other program at once. It is the launcher's own
   start: the log carries on in `aw.log`, the launch data is kept, the player's
   settings are written into `.env` as for any start.
4. The other program gives the clocks their choice again (`MW2_CLOCKS`), reads
   the launch data, and opens its menu.

Nothing is pressed after the choice in the game's menu. There is one black
loading screen where the console restarts the application, and the program's
own start, as at any start.

**Why a restart and not a chain from the running program.** The loader takes
another program only from a process that has no other thread, and the game
holds 44 of the 96 threads an application may have (and 144 MB of their
stacks): the other program would start with half of them, and a second
hand-over would have none. A new process has all.

## From the Homebrew Menu (hold R): the game closes, open it again

The program is another game's, taken over because R was held when it started.
A restart would start that game, so the program does not ask for one. It shows
a notice and closes. Open the game again the way you started it (hold R, choose
Advanced Warfare) **within a minute**: the launcher starts the other program at
once, with no countdown. After a minute the launcher shows its "Carrying on"
screen with the countdown, as before (A starts at once, B stays).

## Which route is which

The launcher decides when it starts, from the application's program id and
the loader it runs under, and writes the answer into `.env`, where the program
reads it:

| `MW2_ROUTE` | meaning | the program asks the system to restart |
|---|---|---|
| `sphaira` | a forwarder sphaira made for this very launcher (its id is `05` and bits 12 to 51 of the SHA-256 of the launcher's path written twice, with or without `sdmc:`) | yes |
| `sphaira-loose` | sphaira's loader in another forwarder's id (`05...`); the id is not the one for this launcher's path, perhaps a forwarder with arguments | yes (the log says "not verified") |
| `tile` | the `nx-home-tile`'s id, `0541574E58000000` | yes |
| `menu` | anything else: the Homebrew Menu opened by holding R (a retail title's id), the album, a forwarder of another make | no |

`.env` also has `MW2_HANDOVER` (`restart`, or no line), `MW2_ROUTE_NOTE` (what the
launcher read: the program id, the loader's name, `argv[0]`), `MW2_LAUNCHER_PID`
(the process the launcher ran in; a program that finds another process's line
does not trust it) and, after a hand-over, `MW2_HANDOVER_COUNT` and
`MW2_HANDOVER_MS` (how long after the program asked the launcher carried on).
`report.txt` has them with the other settings.

`AWNX_HANDOVER` in `.env` overrides the launcher's reading: `restart` asks for the
restart on any route (a forwarder of another make, which you know runs the
launcher), `off` never. Leave it out for `auto`.

## When it does not go by itself

- **The other program or its game file is missing**: the program says which
  (`awmp.nro (or awmp17.nro)`, `aw.nro`, `game/default_mp.xex`...) in a notice
  before closing, and does not restart.
- **The console refuses or ignores the restart**: the notice says so; the
  launcher carries on when you start the game again within a minute.
- **A program that asks again and again soon after it started** (an error that
  restarts it) is let through three times in a row; the fourth time the
  launcher waits for the A.
- A crash never hands over: the program writes `next.txt` only when the title
  asked for the other executable.

## The log

A hand-over writes these lines to `aw.log`, in order (`MW2_LOG_TIME=1` stamps
them):

```
the title asked for default_mp.xex: 1000 bytes of launch data in .../launchdata.bin
handover: giving the clocks back, then asking the system to restart the application
handover: the system took the restart (result 00000000); waiting for it to end this process
--- MW2 recompilation runtime (...) ---                 (the other program, appended to the same file)
launch data: 1000 bytes from the last run
handover: started from the sphaira route (program 05..., loader sphaira ..., argv[0] ...); at its end this program asks the system to restart the application; the launcher carried on from the other executable's note 4210 ms after it was left (hand-over 1 in a row)
```
