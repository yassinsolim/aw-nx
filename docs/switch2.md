# Nintendo Switch 2

aw-nx built for the Nintendo Switch 2 (**aw-nx2**): native Switch 2 programs
(libounce, the Switch 2 Horizon Mesa's NVK, code compiled for its Cortex-A78C
cores), started from the Homebrew Menu under kaiHEN. Still being brought up
on the console: what follows is how it is built and what differs from the
Switch build.

## What differs from the Switch build

| | Switch | Switch 2 |
| --- | --- | --- |
| Platform library | libnx | libounce (the ounce-devkit), `-DMW2_SWITCH2` |
| Vulkan | NVK, `switch/build_mesa.sh` or the nvk-sdk release | the Switch 2 Horizon Mesa 26.2.7 SDK's NVK (`portlibs/switch2`) |
| Recompiled code | `-mcpu=cortex-a57` | `-mcpu=cortex-a78c+crypto` (`switch/cmake/switch-clang.cmake`, `AW_NX_SWITCH2`) |
| Guest memory | mapped with the loader's SVCs, the bank at two addresses | **one 4 GB block of the heap; the bank's second window folded at every access** (below) |
| Window | 1280x720 | **1280x720 by default, 1920x1080 with Resolution 1080p**, handheld and docked (`nwindowSetModeDimensions`) |
| Drawing | the console's 1280x720, Adaptive by default | **720p by default; 1080p draws the frame at twice the size and takes it down to the window; no dynamic resolution** |
| Anti-aliasing | none (the title draws with no multisampling) | FXAA in the presenter's pass when asked for (`MW2_FXAA=1`, `gpu/vulkan/shaders/sharpen.frag`); off by default |
| Buttons | by letter | by letter in the menus; **in play the Switch layout**: the game's bindings with A and B, X and Y swapped (`bind_swap`, `runtime/console.cpp`; `MW2_BUTTONS=letters` leaves them) |
| Exit | `svcExitProcess` | Close Software ends the process at once through ISelfController's Exit, with none of the run's end |
| Adaptive, dynamic scene | on by default | off, whatever `.env` or the launcher says |
| Clocks | the console's own by default; the handheld boost, Nintendo's highest or Horizon-OC's overclock when chosen | the console's own, always (`MW2_CLOCKS=0`; the game neither reads nor sets them): the Switch's clock tables are not this console's |
| Threads | cores 0 to 2 (3 with a patched `hbl.nsp`) | every core the application's mask has |
| Folder | `sdmc:/aw-nx` | `sdmc:/aw-nx2` |
| Launcher | `sdmc:/switch/aw-nx/aw-nx.nro` | `sdmc:/switch/aw-nx2/aw-nx2.nro`; no **Graphics** or **Clocks** setting, no Atmosphère line |

**Why 1080p is 2x and not native 1920x1080.** Advanced Warfare's frame keeps
the console's 1280x720 (`runtime/render_size.cpp`: the title takes no other
frame), and the renderer draws it a whole number of times larger
(`MW2_SCALE`, 1 to 3). 1.5 would be exactly 1080p but needs a fractional
scale through the renderer and its shaders; 2 is the path the PC build
already plays at, and the presenter's pass takes it to the window. The
default is 1 (720p in a 720p window, which the system scales to the screen):
the console's own picture, and the lightest for the graphics chip. At 2 both
the campaign and Exo Zombies measured about 59.5 frames a second in play.

## Guest memory under kaiHEN

Homebrew on the Switch 2 runs inside a game's process, and kaiHEN lets it
call only the SVCs the loader hints: 0x01-0x29, 0x2C-0x2D, 0x32-0x36 and
0x80 on the kaiHEN of November 2026. The Switch build maps the guest's 4 GB
with `svcMapProcessCodeMemory`, `svcSetProcessMemoryPermission` and
`svcMapProcessMemory`; at the first of them the process is ended, with no
exception to catch and no `crash.txt` (the first run's log stopped at the
`image` step). None of the calls kaiHEN allows maps one memory at two
addresses.

So on the Switch 2 (`runtime/switch/guest_memory_switch.cpp`):

- The whole 4 GB space is one block of the heap (most of the console's 9 GB
  is the heap there), zeroed at start-up. Nothing is mapped, committed later
  or committed on touch.
- The physical bank is seen at 0xA0000000 and again at 0xC0000000 on the
  console, and the title uses both. Here 0xC0000000-0xDFFFFFFF is folded onto
  0xA0000000 at every access instead: in the recompiled code by
  `runtime/mmio_hook.h` (the load and store macros, and `PPC_GB`, which
  `switch/mark_stores.sh` puts in place of the base in the addresses
  XenonRecomp writes as plain expressions), and in the runtime by
  `guest::Fold` (`GuestPtr`, `guest::Translate` and the runtime's other reads
  and writes of guest pointers). That is four instructions an access; the
  stack's (an offset from r1, a quarter of them) are left alone as
  `PPC_SP_*`, since the guest's stacks are in its heap, below the bank.
- A library built from sources `mark_stores.sh` has not been through, or not
  for the Switch 2, does not link: the runtime needs `mw2_ppc_aperture_folded`
  from `ppc_guest_folded.cpp`.
- The crash report asks for the thread limits only where those SVCs are
  hinted, and each start-up step is written to the card before it begins, so
  a process kaiHEN ends still says where it was.

## The SD card

```
sdmc:/switch/aw-nx2/aw-nx2.nro   the launcher (the Homebrew Menu's entry)
sdmc:/aw-nx2/bin/                aw.nro, awmp.nro, awmp17.nro
sdmc:/aw-nx2/game/               the Game Disc's files
sdmc:/aw-nx2/dlc/                your title update and packs
```

The game's folder may also be the launcher's own, `sdmc:/switch/aw-nx2`
(`runtime/switch/home.h`): when `sdmc:/aw-nx2/game` has no `default.xex` or
`default_mp.xex` and `sdmc:/switch/aw-nx2/game` does, the launcher and the
game keep everything there instead (settings, logs, caches). The programs in
`bin` are looked for in the other folder too. The Switch build does the same
with `sdmc:/aw-nx` and `sdmc:/switch/aw-nx`.

## Building under Windows, with no WSL

`switch/windows/build.ps1` does every step on Windows itself:

1. XenonRecomp and the title update's patcher with clang-cl and the Visual
   Studio Build Tools' libraries, as `setup/setup.ps1` builds them.
2. `switch/recomp.sh` in devkitPro's MSYS2 (it takes the `.exe` tools there),
   which ends with `switch/mark_stores.sh`.
3. The recompiled code with Windows clang (`switch/ppc`, `AW_NX_SWITCH2=ON`,
   `AW_NX_LLVM_DIR`), driven by the Build Tools' CMake and Ninja.
4. The runtime and the launcher with devkitA64 and
   `$DEVKITPRO/libounce/cmake/Switch2.cmake`.
5. The SD card's files in `out\sd2`.

It needs devkitPro with `switch-dev` and the
[ounce-devkit](https://github.com/ouncebrew/ounce-devkit), Visual Studio
2022 Build Tools (C++), an LLVM release for Windows (18 or later; 20.1.8 was
used), git, and the Switch 2 Horizon Mesa 26.2.7 SDK.

```powershell
powershell -ExecutionPolicy Bypass -File switch\windows\build.ps1 `
    -GameDisc "<the Game Disc's files>" `
    -Dlc "<Content\0000000000000000\41560914 off your console>" `
    -MesaSdk "<mesa-26.2.7-switch2-horizon-sdk>\opt\devkitpro\portlibs\switch2" `
    -Llvm "<LLVM>\bin"
```

`-CopyGame` also copies the Game Disc's files and your packages into
`out\sd2\aw-nx2\game` and `out\sd2\aw-nx2\dlc`. Without `-Dlc` it builds the
campaign and the disc's multiplayer only. Sources recompiled before
`mark_stores.sh` folded addresses are brought up to date by running it again
(`bash switch/mark_stores.sh ppc_aw ppc_aw_mp ppc_aw_mp_tu17`).

## Playing

Start kaiHEN, then open a game while holding **R**: the Homebrew Menu opens
in its place. Choose **Call of Duty: Advanced Warfare**.

## Not known yet

- **Crash reports**: whether kaiHEN lets a CPU exception reach the program
  (and so `crash.txt` be written) is not known; `aw.log` has the step a run
  got to.
- **Audio**: `audout` plays, but ran dry about 2,600 times over a ten-minute
  campaign run.
- **Exit**: the immediate close from Close Software is not yet tested on
  the console.
- **Speed**: what the folded accesses cost the recompiled code has not been
  measured against a build without them.
