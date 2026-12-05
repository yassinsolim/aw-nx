# Third-party software

This repository is licensed under the GPL-3.0-only ([LICENSE](LICENSE)), as
are the projects it derives from: [mw2-recompiled](https://github.com/PaulCombal/mw2-recompiled),
[mw3recomp](https://github.com/the-drk/mw3recomp) and
[mw2-android](https://github.com/OpenPort-Labs/mw2-android). The components
below keep their own licences. Those marked *fetched* are downloaded at build
time and are not stored here.

| component | where | licence |
|---|---|---|
| [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (and its submodules) | fetched into `XenonRecomp/` by `build.sh`, `tools/recomp_mw3.sh` and `setup/setup.ps1`; our changes are `patches/xenonrecomp-mw2.patch` | MIT |
| [SDL 3](https://github.com/libsdl-org/SDL) | fetched by CMake | zlib |
| [Dear ImGui](https://github.com/ocornut/imgui) | fetched by CMake (desktop launcher) | MIT |
| [zlib](https://github.com/madler/zlib) | fetched by CMake | zlib |
| [gsc-tool](https://github.com/xensik/gsc-tool) by xensik: the GSC compiler and the Xbox 360 IW5 tables (instructions, built-in functions and methods, names) behind the Modern Warfare 3 mods folder | fetched by CMake at a pinned commit; used from `runtime/mods_gsc.cpp` | GPL-3.0 |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | fetched by CMake on Windows | Apache-2.0 / MIT |
| FFmpeg, [has207's branch](https://github.com/has207/FFmpeg) with Xenia's XMA decoder | fetched by `third_party/ffmpeg-xenia/CMakeLists.txt`; the configuration headers and codec lists there are Xenia's | LGPL-2.1-or-later (FFmpeg); BSD-3-Clause (Xenia's files) |
| [RenderDoc](https://github.com/baldurk/renderdoc) in-application API header | `third_party/renderdoc/renderdoc_app.h` | MIT (in the file) |
| Barlow fonts | `third_party/fonts/Barlow*.ttf` | SIL OFL 1.1 (`third_party/fonts/OFL.txt`) |
| Michroma font | `third_party/fonts/Michroma-Regular.ttf` | SIL OFL 1.1 (`third_party/fonts/Michroma-OFL.txt`) |
| The Homebrew Menu icon of every NRO: the Advanced Warfare emblem (a reticle ring, a chevron and the "AW" plate), drawn by us from vector shapes, the same picture the [PortZone](https://github.com/JohnUzoka/portzone-nx) store shows. The lettering is [Oxanium](https://github.com/sevmeyer/oxanium) ExtraBold, rendered into the picture; no font file is shipped. Nothing of the game's artwork, logos or fonts | `switch/icon.jpg`, made by `tools/nro_icon.py` from `switch/icon-source.png` | our art, GPL-3.0-only; Oxanium: SIL OFL 1.1 (`third_party/fonts/Oxanium-OFL.txt`) |
| Zone structure definitions from [OpenAssetTools](https://github.com/Laupetin/OpenAssetTools) via [pc2xbox360mw2ools](https://github.com/slanginbeans/pc2xbox360mw2ools) | `launcher/zone/defs/`, `launcher/zone/defs_pc/` (each has a `NOTICE.md`) | GPL-3.0 |
| [FidelityFX Super Resolution 1.0](https://github.com/GPUOpen-Effects/FidelityFX-FSR) by Advanced Micro Devices: its RCAS sharpening filter, written out as GLSL | `runtime/gpu/vulkan/shaders/sharpen.frag` (and its SPIR-V in `sharpen_shaders.inc`) | MIT (in the file) |
| [libadrenotools](https://github.com/bylaws/libadrenotools) | fetched into `third_party/libadrenotools/` | BSD-2-Clause |
| Mesa Turnip driver | fetched, see below | MIT |
| Mesa NVK (Vulkan driver for NVIDIA GPUs), [danfromtico/mesa-switch](https://github.com/danfromtico/mesa-switch) with [mw2nx](https://github.com/kyokoxdev/mw2nx)'s patches (`switch/patches/`) | built by `switch/build_mesa.sh`, or downloaded prebuilt by `switch/setup.sh` from this repository's `nvk-sdk-1a8c1a66d6f` release (`SOURCE.txt` and `LICENSE-mesa.rst` inside); statically linked into the Switch programs | MIT and compatible licences (Mesa's `docs/license.rst`) |
| [libnx](https://github.com/switchbrew/libnx) and [devkitPro](https://devkitpro.org)'s devkitA64, switch-zlib, switch-libexpat and switch-libzstd | installed by `switch/setup.sh` (or taken from devkitPro's Docker image by the online builder); linked into the Switch programs and the launcher | ISC (libnx); GPL-3.0 with the GCC runtime exception (devkitA64's libraries); zlib, MIT and BSD-3-Clause (the portlibs) |
| [mw2nx](https://github.com/kyokoxdev/mw2nx) by kyokoxdev: the Switch approach (the guest memory window, NVK on the Tegra X1) and the Mesa patches | `switch/patches/`, and the design of `runtime/switch/` | GPL-3.0 |
| [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) by AlvaroEPena, at dd18996: how the Switch programs' recompiled code may be built. Its `tools/direct_calls.py` (a call of a function nothing hooks goes to the function itself, the hooks found by the addresses the sources name) and the question its `tools/pgo_check.py` asks of a profile (is it of this code?) | written anew for this runtime's hooks and for clang: `tools/direct_calls.py`, `switch/pgo/pgo_check.py`, the options of `switch/ppc/CMakeLists.txt` | GPL-3.0 |
| sa2-nx's and banjo-nx's way of keeping a counting build's profile on a console (a file a period, numbered by run, through a `.tmp`), from `app/src/banjo_pgo.cpp` on this repository's `rebase` branch | the design of `switch/pgo/counters.cpp`, which writes clang's counters where that wrote GCC's | GPL-3.0 |
| LLVM's description of its profile, `profile/InstrProfData.inc` (compiler-rt) | not stored here: `switch/pgo/counters.cpp`, which is only in a build that records a profile (`PGO=generate`), includes it from the clang it is compiled with | Apache-2.0 with LLVM exceptions |
| [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) by AlvaroEPena (Black Ops II for the Switch, GPL-3.0): the Mesa patch's additions that its comments call bo2-zm-nx (the fingerprint state copy, the copy-engine image copies, the kind views, the dynamic-state and cbuf changes; from its `patches/mesa-bo2zm.patch`) | `switch/patches/mesa-mw2nx.patch` | GPL-3.0 |
| [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) (AlvaroEPena; Black Ops II for the Switch, at `dd18996`): the three weak-symbol structures of its Mesa patch (`patches/mesa-bo2zm.patch`, already in `switch/patches/mesa-mw2nx.patch`) and the way its renderer reads and sets them (`app/src/native/render/bo2zm_native_draws.cpp`, `ControlCopiesNvk` and `ControlKindViewsNvk`), adapted in `runtime/gpu/vulkan/renderer_nvk_switch.cpp`; the build flags of its `app/CMakeLists.txt` and `app/build_switch.sh` (`-O3`, `-flto`, GCC profile-guided optimisation without value profiling, its counters' names and where they are written), adapted in `switch/CMakeLists.txt` and `third_party/ffmpeg-xenia/CMakeLists.txt` | `runtime/gpu/vulkan/renderer_nvk_switch.*`, `switch/CMakeLists.txt` | GPL-3.0 |
| [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) by AlvaroEPena (Call of Duty: Black Ops II on the Switch), read at `dd18996`: the design of holding a title's image-pack reads to a disc's rate (`sdk/src/filesystem/devices/host_path_file.cpp`, `app/src/bo2zm_autoexec.cpp`), written again for this title's read path; the native LZX stream decoder (`app/src/bo2zm_native_lzx.cpp`) adapted to Advanced Warfare's instruction-for-instruction twin of the function, with the shape of the checked phase of `app/src/bo2zm_native_audio.cpp`; and the cache of decoded XMA frames (`sdk/src/audio/xma_context.cpp:55-64,535-551`: a frame keyed by its bits, the frame before it, the rate and the channels, in bounded sets) written again for this decoder, with an exact catch-up of the decoder after a served frame | `runtime/kernel/read_pace.*`, `runtime/kernel/files.cpp`, `runtime/native_lzx.*`, `runtime/native_check.h`, `runtime/apu/xma_frame_cache.h`, `runtime/apu/xma.cpp` | GPL-3.0 |
| [QR Code generator library](https://github.com/nayuki/QR-Code-generator) (C) by Project Nayuki, at 9a217d4 | `switch/launcher/third_party/qrcodegen/` | MIT (in the files) |
| [Horizon-OC](https://github.com/Horizon-OC/Horizon-OC) | not included: the game asks its `hoc-clk` sysmodule, when installed, for a clock override (`runtime/switch/`) | GPL-2.0 |
| [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) by AlvaroEPena, at its release 1.1.0 (`dd18996`): the handheld boost (`MW2_CLOCKS=gpu460`). Adapted from its `sdk/src/ui/switch_apm.cpp`: that the system gives a game its 460.8 MHz configuration for the hand through apm, which of the two such configurations leaves the memory where it is (0x92220008), and that the clocks follow the request some tenths of a second later, so they are read after a wait | `runtime/switch/system_switch.cpp` (`AskHandheld`), `runtime/switch/clock_choice.h` (`kHandheldBoost`) | GPL-3.0 |
| Atmosphère's `hbl.nsp` | not included: `switch/dev/hbl_core3.py` patches the player's own copy | GPL-2.0 |

## Mesa Turnip (Vulkan driver for Qualcomm Adreno)

The Modern Warfare 3 Android app (`com.mw3.recomp`), its multiplayer test
copy (`com.mw3.recomp.mp2`) and the Modern Warfare 2 apps
(`cod.modern.warfare2.sp`, `.mp`) use
a build of the Mesa Turnip driver as their default graphics driver on
Qualcomm devices.

- Project: Mesa, <https://gitlab.freedesktop.org/mesa/mesa> (Turnip is its open
  source Vulkan driver for Adreno GPUs)
- Licence: MIT
- Build used from Android 11 on: Turnip v27.0.0-R2 by StevenMXZ,
  <https://github.com/StevenMXZ/Adreno-Tools-Drivers/releases/download/v39/Turnip_v27.0.0-R2.zip>
  (SHA-256 `8d30be022582d0c03b1918c019540491d00439e14e9e5e1359fe0bb19004f781`)
- Build used on Android 10 and on an Adreno 8xx: the project's own, of Mesa
  at commit `483aff363be4d6913017b834123c8eeaada171d9`, unmodified, compiled
  with NDK r28c for API 29 by `android/build_turnip.sh` (every community
  build needs Android 11's libc, and v27.0.0-R2 predates Mesa's a8xx fixes)

The first is downloaded at build time by `android/fetch_deps.sh` (or
`setup/setup.ps1` on Windows), checked against the hash above and packaged
into the apps' assets; the second is built by `android/fetch_deps.sh`, which
runs the script. Neither is stored in this repository.

Mesa's licence, MIT, as it applies to the Turnip sources both builds are made
from (each file names its own copyright holders; the few files under other
permissive licences are listed in Mesa's `licenses/` directory):

```
Copyright © the Mesa authors

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice (including the next
paragraph) shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
```

## libadrenotools

Loads a driver the player imported (or the one above) without root.
<https://github.com/bylaws/libadrenotools>, fetched by `android/fetch_deps.sh`
(or `setup/setup.ps1`) into `third_party/libadrenotools/` under its own
licence.

## Build tools

`setup/setup.ps1` downloads, into the git-ignored `.toolchain/`, tools that
are used to build but are not part of what is built: Eclipse Temurin JDK 17
(GPL-2.0 with Classpath Exception), the Android SDK, NDK and platform tools
(Android Software Development Kit License Agreement, accepted by the person
running setup), LLVM 18 (Apache-2.0 with LLVM exception), llvm-mingw
(Apache-2.0 with LLVM exception and the mingw-w64 licences), CMake
(BSD-3-Clause), Ninja (Apache-2.0), and when missing, Python (PSF) and
Portable Git (GPL-2.0).

## The build tools' package (`com.recomp.toolchain`)

The package that builds the game code on the phone
([docs/ondevice-build.md](docs/ondevice-build.md)) is published, so everything
in it is there under a licence that allows it, with its notice in the
package (`assets/toolchain/data.zip`, `licences/`). It is built from sources
by `tools/toolchain/build.sh`; none of it is stored in this repository.

| in the package | from | licence |
|---|---|---|
| clang and lld (`libllvm.so`) | [LLVM](https://github.com/llvm/llvm-project) 19.1.7 release sources (SHA-256 in `tools/toolchain/versions.sh`) | Apache-2.0 with LLVM exception |
| libc++ and libc++abi (headers and static libraries), libunwind, the compiler's runtime (`libclang_rt.builtins`, `libatomic`) and its headers | the same LLVM sources | Apache-2.0 with LLVM exception (libc++, libc++abi and libunwind also MIT/NCSA) |
| Android's C library headers | [AOSP bionic](https://android.googlesource.com/platform/bionic), `libc/include`, at the commit in `tools/toolchain/versions.sh` | BSD-style, several holders (`libc/NOTICE`) |
| the kernel's interface headers (`linux/`, `asm/`, `asm-generic/` and the like) | bionic's `libc/kernel/uapi`, which is the Linux kernel's user-space interface with the comments removed | GPL-2.0 with the Linux syscall note: a program compiled against them is not bound by the GPL |
| `libc.so`, `libm.so`, `libdl.so` as a link sees them: empty libraries with bionic's lists of exported names | generated from bionic's `libc.map.txt`, `libm.map.txt`, `libdl.map.txt` by `tools/toolchain/ndk_stubs.py` | BSD-style (libc, libm), Apache-2.0 (libdl) |
| `crtbegin_so.o`, `crtend_so.o` | compiled from bionic's `libc/arch-common/bionic` | BSD-2-Clause |
| XenonRecomp and XenonAnalyse (`libXenonRecomp.so`, `libXenonAnalyse.so`), `ppc_context.h` | [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) at the pinned commit with `patches/xenonrecomp-mw2.patch` | MIT; our patch GPL-3.0-only. Linked into the programs: fmt (MIT), toml++ (MIT), xxHash (BSD-2-Clause), tiny-AES-c (Unlicense), TinySHA1 (permissive, in the file), libmspack (LGPL-2.1) and the PowerPC disassembler of GNU binutils (GPL-2.0-or-later), so the two programs as a whole are distributed under the GPL-3.0, with this repository as their source |
| [SIMDe](https://github.com/simd-everywhere/simde) headers | XenonRecomp's submodule | MIT |

**Not the Android NDK.** The NDK is downloaded under the Android Software
Development Kit License Agreement, which forbids redistributing it except for
its open-source parts under their own licences. Rather than argue which files
those are, the package takes nothing from the NDK's files: the headers and
the lists of names come from AOSP's own repository, the libraries are built
from LLVM's and bionic's sources. The NDK is used as the compiler that builds
them, as it builds the app; what its compiler links into a program it builds
(its libc++ and runtime, in `libllvm.so` and the two recompiler programs) is
LLVM's code under LLVM's licence. Termux's packages were the other candidate:
its `ndk-sysroot` is the NDK's sysroot repackaged, and its clang expects
Termux's own folder and a dozen shared libraries with versioned names, which
Android does not unpack from a package.

## bo2-360-nx (the graphics levels)

`runtime/graphics_preset.h` and `graphics_preset.cpp` take the design of the
graphics levels from [AlvaroEPena/bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx)
(commit dd18996, GPL-3.0, the licence of this repository; `app/src/bo2zm_preset.cpp`,
`docs/features.md`): the five levels High, Medium, Low, Very low and Lowest, High
being the console's own settings, their numbers (draw distance 900, 1200, 1500
and 2500; dynamic lights 0, 0, 1, 2; texture bias 3, 2, 1; model detail 4, 4,
2, 1.5, 1; bodies 2, 4, 8), and the way of setting a dvar that carries the cheat
flag by lifting the flag for the one write. Advanced Warfare's dvar names and
registrations, the fairness rule, the read-back and the code are this project's,
written against Advanced Warfare's three executables.

## bo2-360-nx (the job system's waits)

`runtime/worker_walk.h` follows the approach of
[AlvaroEPena/bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) (commit dd18996,
GPL-3.0, the licence of this repository) to the same fault in Black Ops II's job
system, `app/src/bo2zm_waits.cpp`: its workers' wait and the loops that help
while they wait are made to sleep or yield where the game spun, "nothing of the
game is skipped, only its spinning is replaced", each sleep bounded so that a
change that is missed costs a bounded wait, and the game's own function runs
after it and decides. No code is taken: Advanced Warfare's job system is another
(35 command types, one hint word, three workers on one event), and the walk is
written from its recompiled code.

`runtime/native_check.h` and `runtime/log_line.h` (the checked phase of a native
routine) are the ones the stream decoder came with: one copy, which the walk
uses unchanged.

## Game data

None. Modern Warfare 3 and its executables are Activision's; the player
supplies a disc image of their own copy, and nothing made from it (extracted
files, the decrypted image, generated C++, APKs, executables) is ever committed
or published. `tools/check_no_game_files.py` checks every tracked file.

## bo2-360-nx (the Switch's fourth core)

The placement of the game's threads over the Switch's fourth core
(`runtime/switch/core3_switch.h` and `.cpp`, `tests/core3_test.cpp`,
[docs/fourth-core.md](docs/fourth-core.md)) follows
[AlvaroEPena/bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) (GPL-3.0),
`sdk/src/ui/switch_core3.cpp` and the settings `bo2zm_core3_*` in
`app/src/bo2zm_switch.cpp`, at commit dd18996: keeping every thread off core 3
unless a rule names it, the rule format (`name prefix[:core mask[:priority]]`,
the first match winning), the meter thread on core 3 that reads the core's idle
time and our pinned threads' processor time, and the failsafe (our pinned
threads over 85% of core 3 for 2 s in a row give the core back). It was read and
written again for this game's threads, runtime and logging, not copied. The
forwarder's ThreadInfo word `0x030073F7` and the "CPU Cores" row are read from
the Sphaira they point to ([NaGaa95/sphaira](https://github.com/NaGaa95/sphaira),
`source/owo.cpp`, `source/ui/forwarder_editor.cpp`); nothing of it is included.
Atmosphère's kernel and sysmodule sources and libnx's `thread.h` and `newlib.c`
were read for the facts in `docs/fourth-core.md` and are not included either.
