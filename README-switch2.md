# aw-nx2: Advanced Warfare on the Nintendo Switch 2

This fork builds [aw-nx](https://github.com/yassinsolim/aw-nx) as native
**Nintendo Switch 2** programs: the campaign, multiplayer and Exo Zombies,
recompiled from your own discs, run under **kaiHEN** from the Homebrew Menu.
Everything here was built on Windows itself, with no WSL and no online
builder.

**Status (November 2026):** the campaign and Exo Zombies (multiplayer with
title update 17) start, load and play, at **720p** by default with a fixed
resolution. In play both held about **59.5 frames a second** even with the
heavier 1080p setting. The first start of each title compiles its shaders
and stays on the Advanced Warfare logo for a while; later starts take the
cache.

Never share the programs you build (`aw.nro`, `awmp.nro`, `awmp17.nro`) or
the game's files: they contain the game's code.

---

## What you need

| | Version used | What it is for |
| --- | --- | --- |
| Windows 10/11, x64 | Windows 11 | the build machine |
| [devkitPro](https://devkitpro.org/wiki/Getting_Started) (Windows installer) with `switch-dev` | devkitA64 GCC 16.1.0, libnx 4.12.0 | GCC for the runtime, its MSYS2 bash for the scripts, zlib/zstd/expat from the Switch portlibs |
| `dkp-toolchain-vars` | 1.0.5 | `pacman -S --needed dkp-toolchain-vars` in devkitPro's MSYS2, if `/opt/devkitpro/devkita64.sh` is missing |
| [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) | 20261115b | **libounce** (the Switch 2's libnx), OunceVK, libkaihen, `libounce/cmake/Switch2.cmake` |
| The Switch 2 Horizon **Mesa 26.2.7 SDK** | 26.2.7 | NVK, the Vulkan driver the game draws with (below) |
| Visual Studio 2022 Build Tools | 17.x, "Desktop development with C++" with the **C++ Clang tools** | clang-cl, CMake and Ninja for XenonRecomp; CMake and Ninja for the recompiled code |
| [LLVM for Windows](https://github.com/llvm/llvm-project/releases) | 20.1.8 (18 or later works) | clang, which compiles the recompiled game code for the Switch 2's Cortex-A78C |
| git, Python 3 | | the scripts |
| Vulkan SDK (only to change a shader) | 1.4 | `glslc`, for `tools/gen_sharpen_shaders.py` |

Installing the ounce-devkit (in devkitPro's MSYS2 bash):

```sh
git clone --depth 1 https://github.com/ouncebrew/ounce-devkit.git
cd ounce-devkit && DEVKITPRO=/opt/devkitpro sh install.sh 20261115b
```

It replaces only `$DEVKITPRO/libounce` and `$DEVKITPRO/portlibs/switch2`;
libnx and the Switch 1 portlibs stay as they are. Do not let anything run
`pacman -S switch-dev` over it.

### The Mesa files

The game draws through **NVK from the Switch 2 Horizon Mesa 26.2.7 SDK**
(`mesa-26.2.7-switch2-horizon-sdk.zip`, the SDK OpenBLOPS-NX's and
bo2-switch-port's Switch 2 builds use). Unzip it anywhere; its paths start at
`opt/devkitpro/portlibs/switch2/`. The build passes that folder as
`-MesaSdk` and uses only:

| File | Why |
| --- | --- |
| `include/vulkan/*.h`, `include/vk_video/*.h` | the Vulkan headers the runtime is compiled against |
| `lib/libmesa_vulkan.a` (80 MB) | the whole driver: NVK, NAK, NIL, NIR, the winsys and Mesa's utilities in one archive |

It also needs `libz`, `libzstd` and `libexpat`, which come from devkitPro's
Switch portlibs (`switch-zlib`, `switch-libzstd`, `switch-libexpat`).

The SDK's `lib/libvulkan.a` is not used: it is a linker script
(`INPUT(-lmesa_vulkan ...)`), and `Switch2.cmake` puts the ounce-devkit's
`portlibs/switch2/lib` first on the search path, whose `libvulkan.a` is
**OunceVK**, not Mesa. So `switch/CMakeLists.txt` links `libmesa_vulkan.a` by
its full path. The link maps (`out/switch2-*/<title>.map`) show which one a
build took. The SDK's EGL, GL and GLES libraries, and `uam2rt`, are not used.

### The game's files

- The **Game Disc** of *Call of Duty: Advanced Warfare*, unpacked (the USA/Europe
  disc was used: `default.xex`, `default_mp.xex` and the zones; the
  Latin American Spanish disc is not supported).
- For Exo Zombies, the map packs and `awmp17`: your **title update and packs**
  as copied off the console, `Content\0000000000000000\41560914`
  (title update 0x10/0x15, the Season Pass, the six Compatibility Packs, the
  map packs, the Install Disc's packages).

---

## Building

From a PowerShell in the repository:

```powershell
powershell -ExecutionPolicy Bypass -File switch\windows\build.ps1 `
    -GameDisc "<the Game Disc's files>" `
    -Dlc "<...\Content\0000000000000000\41560914>" `
    -MesaSdk "<mesa-26.2.7-switch2-horizon-sdk>\opt\devkitpro\portlibs\switch2" `
    -Llvm "<LLVM>\bin" `
    -CopyGame
```

`-Icon <a 256x256 PNG or JPEG>` sets the launcher's Homebrew Menu icon;
without it an `icon.png` (or `icon.jpg`) in the folder that holds the
repository is used, and the project's own, `switch/icon.jpg` (the Advanced
Warfare emblem, [tools/nro_icon.py](tools/nro_icon.py)), otherwise: that one
is on every program too. The script takes the icon out of each NRO it built
and stops if it is not the one meant.

Without `-Dlc` it builds the campaign and the disc's multiplayer only.
`-CopyGame` also copies the Game Disc and your packages into the SD card's
folder. Every step whose output is there is skipped, so a second run only
rebuilds what changed; the logs are in `out\logs`.

What it does:

1. **XenonRecomp**: clones it at the commit `switch/build.sh` pins, applies
   `switch/patches/xenonrecomp-mw2.patch`, and builds it and the title
   update's patcher (`xexpatch.exe`) with **clang-cl** and the Build Tools'
   libraries, from a clean `PATH` (devkitPro's MSYS2 on the `PATH` breaks
   `vcvars`).
2. **Recompiles** each title's Xbox 360 code to C++ (`switch/recomp.sh` in
   devkitPro's MSYS2 bash, with the `.exe` tools), then
   `switch/mark_stores.sh` rewrites its memory accesses for the Switch's
   memory watch and the Switch 2's folded window (below).
3. **The recompiled code** of each title, with Windows clang for
   `-mcpu=cortex-a78c+crypto` (`switch/ppc`, `switch/cmake/switch-clang.cmake`
   with `AW_NX_SWITCH2=ON`), driven by the Build Tools' CMake and Ninja:
   `libppc_aw.a`, `libppc_aw_mp.a`, `libppc_aw_mp_tu17.a` (45 to 48 MB).
4. **The runtime** for each title (`aw.nro`, `awmp.nro`, `awmp17.nro`) and
   **the launcher** (`aw-nx2.nro`) with devkitA64 and
   `$DEVKITPRO/libounce/cmake/Switch2.cmake`, linked with libounce and
   Mesa's NVK.
5. **The SD card's files** in `out\sd2`.

Why no WSL: XenonRecomp builds with clang-cl, and devkitPro's MSYS2 runs the
shell scripts and devkitA64 natively. Two Windows details the scripts handle:
MSYS2 translates `/c/...` paths on a command line but not inside a response
file, so the runtime's objects go through response files and its libraries
do not; and a CMake warning on stderr would stop PowerShell 5.1, so native
commands run with `ErrorActionPreference` relaxed and are judged by their
exit code.

---

## On the SD card

```
sdmc:/switch/aw-nx2/aw-nx2.nro   the launcher (the Homebrew Menu's entry)
sdmc:/aw-nx2/bin/                aw.nro, awmp.nro, awmp17.nro
sdmc:/aw-nx2/game/               the Game Disc's files
sdmc:/aw-nx2/dlc/                your title update and packs
```

`aw-nx2` goes at the root of the card. When `sdmc:/aw-nx2/game` has no
`default.xex` and `sdmc:/switch/aw-nx2/game` has one, everything is kept in
`sdmc:/switch/aw-nx2` instead; the programs in `bin` are looked for in both
(`runtime/switch/home.h`). Settings, logs and caches are in the same folder
(`.env`, `aw.log`, `aw-previous.log`, `cache/`, `crash.txt`, `exit.txt`).

To play: start kaiHEN, open a game while holding **R** (the Homebrew Menu
opens in its place) and choose *Call of Duty: Advanced Warfare*.

### The launcher's Switch 2 settings

| Setting | Default | |
| --- | --- | --- |
| Resolution | **720p** | the game's own 1280x720 in a 720p window, which the system scales to the screen (`MW2_SCALE=1`). 1080p draws the frame at twice the size and shows it in a 1920x1080 window: sharper, and more for the graphics chip (`MW2_SCALE=2`) |
| Anti-aliasing | **Off** | the title draws with no multisampling; FXAA (`MW2_FXAA=1`) smooths its edges on the way to the screen |
| Button layout | **Switch** | in play, the layout picked in the game's options with A and B, and X and Y, swapped (B jumps where the Xbox's A is), through the game's own `bind_swap`; the menus keep A to confirm. Default leaves the layout as it is (`MW2_BUTTONS=letters`) |
| Frame rate counter | Off | frames shown in the last second, the longest frame, a graph (`MW2_SHOW_FPS=1`) |

---

## What had to change for the Switch 2

Upstream builds for the Switch 1 under Atmosphère. On the Switch 2:

- **Toolchain**: libounce instead of libnx, `-mcpu=cortex-a78c+crypto`,
  `__SWITCH2__` / `MW2_SWITCH2`, NVK from the Switch 2 Mesa SDK linked by path.
- **Guest memory** (`runtime/switch/guest_memory_switch.cpp`). kaiHEN lets a
  homebrew program call only the SVCs its loader hints (0x01-0x29,
  0x2C-0x2D, 0x32-0x36 and 0x80 on this kaiHEN), and **ends the process at
  any other, with no exception and no crash report**. The Switch 1 build
  maps the guest's 4 GB with `svcMapProcessCodeMemory`,
  `svcSetProcessMemoryPermission` and `svcMapProcessMemory`: the first run
  died there. Now the whole 4 GB space is one block of the heap (kaiHEN
  gives about 8.8 GB), zeroed, and nothing is mapped.
- **The bank's second window**. The Xbox 360 sees its 512 MB at 0xA0000000
  and again at 0xC0000000, and the title uses both; nothing kaiHEN allows maps
  one memory twice. So 0xC0000000-0xDFFFFFFF is folded onto 0xA0000000 at
  every access: in the recompiled code (`runtime/mmio_hook.h`'s load and
  store macros, and `PPC_GB`, which `switch/mark_stores.sh` puts in place of
  the base in the addresses XenonRecomp writes as plain expressions), and in
  the runtime (`guest::Fold`, through `GuestPtr`). Accesses at an offset from
  r1, a quarter of them, are the guest's stacks and are left alone. A library
  not built so does not link (`mw2_ppc_aperture_folded`).
- **The allocator**. libounce's malloc is mimalloc over the heap, and it
  serves a block aligned beyond 64 KB from a pool of at most 128 MB: the 4 GB
  block is a plain `malloc`, aligned by hand. `mallinfo` does not describe
  this heap; `heapGetFreeSize()` (`switch2/memory/heap.h`) does.
- **Exit**. The HOME menu's Close Software gives a game a few seconds; the
  run's end (the GPU's shutdown, a 290 MB pipeline cache, the reports) took
  longer, and the system's end of the process was a crash at the HOME menu.
  Now a close from the system ends the process at once, asking the system to
  close the application (ISelfController's Exit, as bo2-switch-port does);
  the caches are saved every ten seconds as the game goes.
- **The log** is written to the card at every start-up step, so a process
  kaiHEN ends still says where it was; the crash report skips the SVCs the
  loader does not hint.
- **Display**: 720p by default with no dynamic resolution, no adaptive
  governor, the system's clocks, every application core; FXAA in the
  presenter's pass, off by default (`runtime/gpu/vulkan/shaders/sharpen.frag`).
- **Buttons**: the Switch layout swaps the game's bindings in play only
  (`runtime/console.cpp`): each time the game puts its gamepad layout into
  effect (`T_Gamepad_ApplyConfig` in `runtime/title.h`, at the profile's load
  and at each change in the options) the runtime runs the game's own
  `bind_swap BUTTON_A BUTTON_B` and `bind_swap BUTTON_X BUTTON_Y` after it,
  as the layout itself is run. The controller itself goes by the letters,
  so every menu keeps A to confirm. The prompts in play name the Switch
  button to press: the ones drawn from a key's shown name follow the swapped
  bindings by themselves, and the campaign's drawn from a key's name (the
  reload on the weapon, the exo descent) are given the other button of each
  pair in Key_KeynumToString (`T_Key_KeynumToString`, its untranslated names
  only). It is set in the launcher's Settings,
  Button layout; the game's own options are unchanged.
- **Start-up**: Mesa's disk cache of shaders (`sdmc:/config/mesa/shader-cache`)
  is off (`MESA_SHADER_CACHE_DISABLE`): it was read whole before the first
  frame (466 MB after a few sessions) and holds what the runtime's pipeline
  cache (`cache/pipeline-uniform.vkcache`) already does.
- **Online**: the relay is `MW2_NETWORK=server`,
  `MW2_SERVER=mw3.yassin.app:3074`, the launcher's defaults. Title update
  17 asks the DemonWare stand-in for `social_tu20.cfg` and
  `playlists_tu20.aggr` (a version 2 aggregate with one recipe); answered
  with the disc's names only, Xbox LIVE ended in `EXE_DEMONWARE_DISCONNECT`.
  `runtime/online/demonware.cpp` has aw-recomp's fix (e1068a5).
  `NetDll_WSACloseEvent` is implemented too. Every end of an online game
  logs who ended it (`online: the title ends its online game`), and
  `MW2_TRACE_DW=1` in `.env` logs each DemonWare task.
- **Names**: `sdmc:/aw-nx2` and `aw-nx2.nro`, so one card can hold the
  Switch 1 build too.

[docs/switch2.md](docs/switch2.md) has more of the detail.

---

## When something goes wrong

Send `aw.log` and `aw-previous.log` from the game's folder, and `crash.txt`
or `exit.txt` if they are there. A run that stops with nothing after a
`step:` line was ended by the system in that step. The `.elf` beside each
`.nro` in `out\switch2-<title>` turns a report's `aw+<offset>` lines into
functions:

```powershell
C:\devkitPro\devkitA64\bin\aarch64-none-elf-addr2line.exe -f -C -e out\switch2-aw\aw.elf 0x1bc338
```
