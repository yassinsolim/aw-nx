# Advanced Warfare on the ultimate base: what was done, and how far it runs

The working notes of the rebase (the base's prompt asks for `docs/<SHORT>-ultimate-notes.md`): every game-specific
fix, the key table, and the state of each step. The plan and inventory are in
[ultimate-rebase-plan.md](ultimate-rebase-plan.md). Only what was seen is written as fact; the rest is marked
**[UNVERIFIED]**.

## R0: references and tools (2026-11-29)

| Tool | Here |
|---|---|
| Visual Studio Build Tools | 18 (MSVC 14.50.35717, Windows SDK 10.0.26100), with its CMake and Ninja, as `tools/pc_env.bat` expects |
| clang | LLVM 23.1.6 (`winget install LLVM.LLVM`, `C:\Program Files\LLVM`); the base uses MSYS2's clang 22. `LLVM_BIN` in `pc_env.bat` |
| Python | 3.12 with `xxhash` and `Pillow` (`REX_PYTHON_DIR`) |
| Host tools | `tools\cfg_host_nx.bat`, `tools\build_host_nx.bat rexglue`: `sdk/out/win-amd64/rexglue.exe`, 790 steps; `tools\build_glslang.bat`: `out/glslang/StandAlone/glslangValidator.exe` (the PC build stops without it) |
| devkitPro (the Switch build) | WSL Ubuntu-24.04, `/opt/devkitpro` (`D:\recomp\SwitchSetup\setup.md`): not used yet |

Not done in R0: `tools/deko3d_build_tools.sh` (SPIRV-Cross and the PC uam: R4), Ryujinx's data folder, RenderDoc.

### The three executables (`tools/extract_iso.py --xex-only`, `tools/stfs_extract.py`, `tools/xex_info.py`)

| | Campaign | Disc multiplayer | Title update |
|---|---|---|---|
| File | Game Disc `default.xex` | Game Disc `default_mp.xex` | `tu00000015_00000000`: `default_mp.xexp` (and a `default.xexp` for the campaign) |
| Size | 9,134,080 | 10,412,032 | 3,440,640 (1,411,072) |
| SHA-256 | `a8b1e99c…f8376a73` | `3ef96359…b717b265f8` | `53a3a9e7…75f0d45f` (`d94a7de6…01b31807`) |
| Original name | `default.pe` | `default_mp.pe` | a delta patch: source version 1.4.43850.250, target version 0.0.0.21 |
| Entry point | `0x8263ED28` | `0x8213A6D0` | |
| Image size at `0x82000000` | `0x2D90000` | `0x2CB0000` | `0x2F60000` after the patch |
| Imports | xam.xex 244 records, xboxkrnl.exe 344, both 2.0.21256.0 | 266 and 343 | |
| Static libraries | XGRAPHC, XAPILIB, XBOXKRNL, XAUDIO2, XAPOBA, XNET, XONLINE, XHV2, XPARTY, XMCORE, XGSVCEP, XAUTH, XHTTP and **D3D9LTCG, all 2.0.21256.0**; LIBCMT 2.0.11886.0 | the same | |

So the plan's first fact holds for both executables on the disc: XDK 2.0.21256 with the link-time-generated Direct3D,
for which the base has no hook signature table. The two disc hashes are the ones aw-recomp's notes give. The title
update package on the NAS has a `default.xexp` for the campaign too (aw-nx runs the campaign from the disc's
executable; so does this tree for now). Whether the SDK's patcher makes aw-nx's known patched image
(`9112629a…af55`) from `default_mp.xex` + `default_mp.xexp` is R7's check [UNVERIFIED].

## R2: the campaign's code generation

Config: `app/renut_manifest.toml` (the base's), `app/renut_config.toml`, `app/config/renut_funcs.toml`,
`app/overrides.toml`. `app/assets` is a junction to a folder holding only the disc's two executables.

| Step | Result |
|---|---|
| First generation, aw-recomp's 44 hand extents | refused: 3 overlap another (`0x8212A7B4`, `0x8212A7CC` inside `0x8212A768`; `0x825F8260` inside `0x825F8188`). Dropped: ReXGlue finds those entries itself |
| Second | 1 analysis error: `0x823F1FC8`, a leaf reached only by a tail jump. Declared with its end |
| Third | **clean: 35,405 functions**, 221 files, 114 MB, 39 s. No jump-table error; aw-recomp's switch-table lists were not needed to generate (not yet compared entry by entry) |
| `tools/post_codegen.py`, in full | runs to "optimised codegen steps done" (about 10 minutes); 0 machine copies (the lists are empty) |
| `tools/built_ptr_scan.py` | 2 candidates, both real, registered in `overrides.toml` (`0x824A7F38`, `0x825297F0`); 0 after |
| `tools/cc_entry_census.py` | "pointer-reached functions reading v0 or v32-v63 on entry (must be none): **none**" |
| `tools/cc_exit_census.py`, `cc_exit_reads.py` | 52 of 4,219 indirect call sites listed, 6 forms: `vsububm` / `vcmpgtsb` whose listed register is the **destination** (`vcmpgtsb v10,v0,v13` in `sub_82729B68`: the tool has no operand table for these two and counts the written register as read), and `twi 31,r0,22`, a trap. No value-dependent read |
| PC compile | 2 errors, one cause: aw-recomp's extents for `0x825D11A0` and `0x825F8188` run over the next function, and the generator wrote a `goto` to a label it never emitted. Both ended at the next function |

**Counting branches that leave their function.** Five functions have a `bdzf` chain (a small switch) whose first
branch goes to the address right after the function: padding (`0x825F7760` → `0x825F77A4`, `0x825F82E0` → `0x825F8334`,
both a zero word) or the next function's `mflr` (in `sub_825D11A0` → `0x825D1310`, `0x825F8078` → `0x825F8188`, in
`sub_825F8188` → `0x825F8260`). Where the
function has a frame at that point it is not a tail call: it reads as the compiler's unreachable case. The generator
writes `/* branch to 0x… outside function */ return;` for each. Harmless if the case is unreachable, as the code
says; a trap there would be the safer form [not changed].

**Not on yet:** `non_volatile_as_local`, `elide_lr_stores`, `non_argument_as_local` (each needs this game's audit),
and with them most of what the passes can remove. aw-recomp's instruction fixes (`rlwimi.` / `rldicl.` record forms,
`vupkd3d128`, `mulhd`, `vminsw`, ...) are not carried; ReXGlue's forms at those sites are not yet checked
[UNVERIFIED], and `tools/ppc_tests` was not run.

## Changes to the base that are not Advanced Warfare's own (for the handoff, step 11 of the prompt)

1. `sdk/src/system/runtime.cpp`, `sdk/src/ui/rex_app.cpp`, `app/src/renut_app.h`: `game_data_root` may be a disc
   image; a file is mounted with `DiscImageDevice`. The base only took a folder.
2. `tools/pc_env.bat`: the compiler's and Python's folders from the environment.
3. `tools/run_pc.ps1`: the game's path from `-Game` or `AW_GAME` (the default was the author's Katamari folder).
4. `tools/build_pc.bat` needs `tools\build_glslang.bat` first; `docs/building.md` does not say so.

## The keys: v0.3.0's `.env` lines and the base's

v0.3.0 reads `MW2_*` lines from the launcher's `.env`; the base reads toml keys (1,591 of them defined in this
tree). Nothing reads the old lines yet: the Switch build is R5, and this table is its to-do list. "None" means the
base has no such key and the behaviour is grafted or dropped as the plan says.

| v0.3.0 line | What it does | Base equivalent | The rebased build |
|---|---|---|---|
| `MW2_LOG_FILE`, `MW2_LOG_APPEND`, `MW2_LOG_TIME` | the log's path and form | `log_file` (the SDK numbers its logs) | keeps `sdmc:/aw-nx/aw.log`; the old lines ignored with a log line |
| `MW2_FPS_LIMIT` | frame cap | `frame_cap` ("Off" or a number) | reads the old line |
| `MW2_SHOW_FPS` | the counter | `banjo_show_fps` | reads the old line |
| `MW2_CPU_MHZ`, `MW2_GPU_MHZ`, `MW2_EMC_MHZ`, `MW2_CLOCKS` | sets or reports clocks | none sets clocks; `banjo_gpu_boost` asks `apm` for the official 460.8 MHz handheld profile | ignored with a log line: stock clocks are the target, and the clocks read back go on every report line (to be grafted into the 10-second line) |
| `MW2_CORE3`, `MW2_GUEST_PRIORITY`, `MW2_GUEST_PRIORITIES`, `MW2_HOST_ORDER` | threads and cores | `four_core_mode`, `switch_thread_cores`, `switch_thread_priorities`, `banjo_renut_core_layout` | decided again from this game's own profiles (R8) |
| `MW2_REPORT`, `MW2_REPORT_SECONDS`, `MW2_REPORT_EVERY`, `MW2_HEARTBEAT`, `MW2_POWER_LOG`, `MW2_STUTTERS`, `MW2_PROFILE`, `MW2_WATCH`, `MW2_WATCHDOG` | our reports, profiler and watchdog | Renut's 10-second lines, `app/src/profiler` (`switch_profile_*`), `banjo_stall_watch_seconds` | the base's; per-thread CPU ms and GPU ms a frame must be on the line (the 16.6 ms budget) |
| `MW2_NO_MSAA` | MSAA off | `msaa_level` (1, 2, 4) | reads the old line as `msaa_level = 1` |
| `MW2_NO_SHADOW`, `MW2_POST`, `MW2_LOD_BIAS`, `MW2_SCENE_DYNAMIC`, `MW2_ADAPTIVE`, `MW2_VERTEX_UNIFORMS` | picture-changing options of our renderer | `banjo_renut_dynamic_resolution*`, `disable_shadows`, `resolution_scale` exist; the rest none | ignored at first (stock baseline is the title's own picture); back as named configs |
| `MW2_PIPELINE_CACHE`, `MW2_SHADER_CACHE`, `MW2_ASYNC_PIPELINES` | our Vulkan caches | `banjo_renut_pipeline_cache`, the DKSH cache | ignored: another renderer |
| `MW2_FOV` | field of view | none | graft (`field_of_view.cpp`), reads the old line |
| `MW2_BUTTONS` | button letters | `input_xbox_layout`, the `[input_pN]` tables | reads the old line |
| `MW2_NAME` | the player's name | the SDK's profile (guest sign-in, `gamer_picture_user`) | reads the old line [UNVERIFIED which key] |
| `MW2_BOTS`, `MW2_BOT_SKILL`, `MW2_BOT_TEAMS`, `MW2_UNLOCK_ALL` | bots, unlocks | none | graft (R6), reads the old lines |
| `MW2_NETWORK`, `MW2_SERVER`, `MW2_SERVER_PASSWORD`, `MW2_LIVE`, `MW2_LAN_ACCEPT`, `MW2_NET_LINK` | the online service and relay | none (`guest_network`, `net_offline_sockets` are the SDK's own) | graft with `runtime/online` (R6), reads the old lines |
| `MW2_NO_RECORDING`, `MW2_FAULT_TEST` | diagnostics | none | dropped |

## R2: the PC build and the first runs (2026-11-29)

**The build.** `tools\build_pc.bat` (clang 23, VS 18 Build Tools): `app/out/pc/renut.exe` (64.7 MB),
`rexruntime.dll`, `rexgpu-xenos.dll`. Three things stood in the way, none of them the game's:

1. `out/glslang/StandAlone/glslangValidator.exe` must exist first (`tools\build_glslang.bat`).
2. **The build without Renut does not link** (`BANJO_RENUT_RENDERER=OFF`, `build_pc.bat`'s default): the frame
   limiter and the profiler overlay call `banjo::display_sync` and `renut::frame_stats`, compiled only by
   `cmake/banjo_renut_gpu.cmake`, and those need plume. Built instead with
   `-DBANJO_RENUT_RENDERER=ON -DKATAMARI_RENUT_HOOKS=OFF`: Renut compiled in, none of its hooks registered (they are at
   Katamari's addresses), and the run uses `--gpu_plugin=xenos --banjo_renderer=emulated`.
3. Renut's XenosRecomp needs Microsoft's DXC binaries (`app/thirdparty/reblue-XenosRecomp/thirdparty/dxc-bin/lib/x64`,
   `bin/x64`), which the base's tree does not carry: copied from github.com/renderbag/dxc-bin (`12395e3`), git-ignored.

**`tools/pointer_fixpoint.py`.** The first run stopped on a virtual function in a gap (below). The tool's first pass
rejected all 52 candidates as "no code": two of them (`0x82240A2C`, `0x825A7744`) lie inside hand-declared leaf
functions, and the generator refused the whole scratch config. Fixed in the tool (candidates inside a declared extent
are left out); then 35 + 1 accepted into `app/overrides.toml`, 15 rejected rightly (`0x827039E4` ...: import thunks,
a record word pair and `mtctr r11; bctr`), fixpoint at pass 3. `built_ptr_scan.py` after: 0 candidates, 35,730
functions registered.

**The run** (`tools/run_pc.ps1 -Visible -Game <Game Disc .iso> -UserData <folder> -Extra "--gpu_plugin=xenos
--banjo_renderer=emulated --renut_dlc_folder=<folder with the Install Disc's two packages>"`):

| Run | How far | Evidence (`out/pc_runs/<name>/<name>.log`, not committed) |
|---|---|---|
| `boot1` | The disc image mounted; both Install Disc packages registered and read in place ("DLC: 2 package(s) read in place ... (nothing unpacked)"); the instruction forms self-check "44534 of 44534 results as expected"; five guest threads; `SetInterruptCallback(820DF010, ...)`; then **"Call to invalid or unregistered function at guest address 0x826578E0"** (lr `826576A0`, a virtual call) | 1.0 s of log |
| `boot2`, after the fixpoint | Past that: 13 guest threads, the audio endpoint opened and "render driver client 0 registered (callback 8266DAD0)", two notification listeners, the fastfile loads begin (`update:\...` paths fail as no update device is mounted; no failure is logged for the disc's own). Then the title calls **`XamLoaderLaunchTitle '\Device\Harddisk0\Partition1\default.xex'` with 1016 bytes of launch data** and the PC host ends ("Execution complete") | 0.5 s after the first guest thread; no frame presented, **no screenshot** |
| `boot3` | The relaunch carried across on the PC (below) and its launch data logged: **"Error during initialization: WARNING: Couldn't allocate IP port"**. A fatal `Com_Error`, so the title relaunched itself without end | `[loader] launch data head ... text:` |
| `boot5` | With `--net_offline_sockets=true` past that; then the process ended with no log line: `std::abort` from `ppc_longjmp` (the next `Com_Error`), its stack in `boot5/crash.txt` | post-codegen bug, below |
| `boot6` | **The title screen** ("Press START") at 30 s, the attract movie at 80 s | `boot6/captura_003_0030s.png`, `captura_008_0080s.png` |
| `menu8` | From an empty profile by `--input_script`: Brightness, Safe Area Adjustment, **the main menu**, Campaign, New Game, the autosave notice, Select Difficulty, Seoul's loading movie, the Exo Type card, **Seoul's drop pod** | `menu8/sheet.jpg`, `sheet_b.jpg` |
| `seoul1` | In Seoul: "Tap X to Pull Lever" (failed twice, "You failed to save your Squad Mate", then passed), the harness, "Press RS to Open Hatch" (the script had no stick click yet). The picture is washed white: the exposure (below). `savegame.svg` (1,181,497 bytes) is in the profile after it, and the next runs' logs open it at the menu (`[save] open 'savegame.svg' (root save0)`) | `seoul1/sheet_a.jpg`, `sheet.jpg` |
| `seoul2` (`--readback_resolve=fast`), `seoul4` (`full`) | The exposure right; the hatch opens, **Seoul's skyline**, the fall through the building; then the picture is **black (every pixel 0) to the end of the run**, 150 s, with no error in the log and the title still reading its files | `seoul2/sheet_a.jpg`, `seoul4/sheet.jpg` |

**What was wrong, and what was changed:**

1. **The relaunch was a fatal error, not a hand-over.** An IW engine's fatal `Com_Error` writes its message as launch
   data and launches its own executable again, to show the message at the next start. The message was the network
   start-up's: `socket()` fails with the SDK's default `guest_network = false`. aw-recomp's runtime never met it
   because its sockets always open (`runtime/kernel/net.cpp`). Fixed in the app (`renut_app.h`, `OnPreSetup`): without
   `guest_network` the title gets the SDK's offline sockets (`net_offline_sockets`, port 55), on every host.
2. **The relaunch itself on the PC host** (`sdk/src/kernel/xam/xam_info.cpp`): as on the Switch, the launch data goes
   to `relaunch.bin` beside the program, the same command line is started as a new process, and this one ends; the
   next start's `XamLoaderGetLaunchData` answers from the file. The Switch path is unchanged. `tools/run_pc.ps1`
   follows the new process and leaves none behind. The launch data's head and printable runs are logged at every
   `XamLoaderLaunchTitle`. The real use, the campaign's hand-over to the multiplayer's executable, is another program
   and is not built yet (R6).
3. **`ppc_longjmp` aborted** (`tools/leaf_dead_stores.py`): the generator's `ppc_setjmp` / `ppc_longjmp` are not
   `name(ctx, base)` calls, so the liveness passes took them to read nothing and `tools/dead_ctx_defs.py` left out
   the load of the buffer's address into r3 before `longjmp`. The host map had no such buffer: `std::abort`. Both
   now read every register. A bug of the base's tool for a title with `setjmp_address`.
4. **Diagnosis kept:** `app/src/aw/engine_log.cpp` logs `Com_Error` and the Lua library's errors (aw-recomp's
   addresses); the PC crash report (`logs/crash.txt`) also takes `abort()`; `input_script` knows the stick clicks
   `LS` and `RS`.

**The first-run screens by script.** Brightness shows "Press A to continue" only after the brightness was moved, and
Safe Area Adjustment after a stick move (the d-pad moves the first, not the second); `A` is ignored for a few seconds
after each. What works from an empty profile, whatever the timing: `START`, then every 7 s `LSLEFT@0.8`, `LSRIGHT@0.8`
(2 s later), `A` (2.5 s after that), until the loading movie.

**The exposure** (aw-recomp's AW-BRINGUP, "The exposure"): the title reads its scene luminance back from a resolved
16x16 float texture. The SDK's emulated GPU answers with `--readback_resolve=fast --d3d12_readback_resolve=true`
(`seoul2`); without them Seoul is a white wash (`seoul1`). Renut needs its own answer (R3 / R5).

**`update:`.** The title update's package (`tu00000015_00000000`), as R0 extracted it, holds the two patches,
`default.xexp` and `default_mp.xexp`, and nothing else. The campaign's generated code is of the disc's `default.xex`,
as aw-recomp's campaign was (its hooks' addresses are that image's), so `update:` stays unmounted for this program:
the SDK applies a patch it finds at `update:\default.xexp` (`user_module.cpp`), and a patched image under code
generated from the unpatched one cannot run [INFERENCE: not tried]. The `update:\*.ff` opens in the log fail and the
title goes on to `D:\`, as it must on a console with no update [INFERENCE]. Title update 17 is the multiplayer's
third program (R7): generated from the patched image, with `--update_data_root` on the update's folder, which the
SDK's loader already takes.

**The kernel checklist** (ultimate-rebase-plan.md), against these runs:

| | State |
|---|---|
| 1. The imported kernel variables | passed by running: the device is made (`VdHSIOCalibrationLock` around `VdRetrainEDRAM`) and frames are presented |
| 2. `NtCreateSemaphore` with four arguments | the SDK's has four (`xboxkrnl_threading.cpp`); XAudio2 starts ("render driver client 0 registered") |
| 3. The XAudio2 callback handed the address of its context word | the SDK wraps the argument as Xenia does (`audio_system.cpp`, `wrapped_callback_arg`); sound itself not checked: the runs are muted |
| 4. `XamUserGetDeviceContext` failing for players not signed in | the SDK fails for users other than 0 (`xam_input.cpp`); the menus take the pad's input |
| 5. The imports list | the only stubs logged in any run: `XamVoiceSetMicArrayIdleUsers` (4 times) and `XamBackgroundDownloadSetMode` (twice) |
| 6. Kernel objects' lock under load, the sound thread, sockets off the game threads | not measured (a performance item: R8) |
| 7. Checkpoints to the save | a save is written in Seoul and opened again by the next run; whether Resume Game was the entry the script chose was not looked at. Later checkpoints, the hand-over to the multiplayer and the "corrupt Content Pack" notice not reached |

**Next blockers, in order:**

1. **Black after Seoul's fall** (`seoul2`, `seoul4`): the cause is not known.
2. `tools/run_pc_verify.ps1`, the CG-13 census and the other censuses: not run yet (gameplay is there now).
3. R3: [aw-renut-hooks.md](aw-renut-hooks.md).

## After R2: the black picture, R3's second pass, the first console build (2026-11-29, later)

**Black after Seoul's fall: the host's render target formats.** What was tried, each a run of the same pad script
(`out/pc_runs/<name>`, not committed):

| Run | Options | After the fall |
|---|---|---|
| `diag1`, `lim3` | readback of every resolve; a log line of what the title reads | black; the two luminance resolves (4096 bytes each, at `1E542000` / `1E543000`) hold no NaN or infinity, and read about 5.0 in every texel from the moment of the black (below 1 before) |
| `lim4` | `readback_resolve_max_bytes=4096` (new: only the luminance resolves are written back, 2 instead of about 12 a frame) | black: the readback's megabytes over guest memory were not the cause |
| `rov2` | the same and `render_target_path_d3d12=rov` | **plays on**: the city from the hotel floor, the weapon in hand and firing (the battery counts 30, 25, 22), the objective marker, to the run's end at 595 s, 260 s after the fall |

So the fault is in the D3D12 path that keeps the console's render targets in the host's own formats; the path that
keeps their bits exactly is right. Which format or blend it is was not narrowed. The four options (`--readback_resolve=fast
--d3d12_readback_resolve=true --readback_resolve_max_bytes=4096 --render_target_path_d3d12=rov`) are command-line
options: setting them by name in the app's `OnPreSetup` did not take effect (`final1`, no options: the white wash,
then black at the same place, so the black needs no readback either). Earlier reading
"the run without the readback options did not go black" was wrong: that run (`seoul3`) had not reached the place.
The Install Disc's movies (`D:\english\drop_pod_glass_*.bik`, `seoul_load.bik`) are not found on the PC: the folder
given as `renut_dlc_folder` holds extracted files, which the DLC reader leaves alone ("is not an Xbox 360 package").

**R3** is in [aw-renut-hooks.md](aw-renut-hooks.md): the layout is in, 281 of 369 hook lines are placed, the build
with the hooks on links. Renut has not drawn a frame: the game draws through command buffers, which are not bound.

**The Switch build (R5's start).** Built in WSL (`/root/nx/aw-rebase`, a copy of this tree; devkitA64 r29, the NVK
SDK of aw-nx, SPIRV-Cross and the tree's uam built for Linux, `glslangValidator` from apt, Python `xxhash`):
`-DREXGLUE_SWITCH_NVK=ON -DKATAMARI_RENUT_HOOKS=OFF`, 62.6 MB. The shader cache source is made on Windows
(`tools/renut_switch_shader_cache.py --pc app/out/pc`: no game shader yet, R4) and its path rewritten for WSL.
Deployed with nxdev to `sdmc:/switch/aw-rebase/` with a `katamari.toml` (`gpu_plugin = "xenos"`,
`banjo_renderer = "emulated"`, the pad script), the game from `sdmc:/aw-nx/game`, a profile of its own (no save of
the player's touched).

| | Seen on the console (OLED, in the hand, 98 % battery; the boot entry was **not** checked: the clocks are the log's) |
|---|---|
| Clocks read back | CPU 1020.0 MHz, GPU 460.8 MHz (the `apm` profile the base asks for; 307.2 before), memory 1331.2 MHz, 4 cores (mask 0xF) |
| Runs | the title starts, 13 guest threads, the Bink threads decode, sound is mixed |
| Frames | **9.4 a second, the picture black**: `VulkanPresenter: Failed to acquire the swapchain image` every 107 ms for the whole run (300 s); the profile's "window queue 0.0" |
| A frame | 79 draws, 35 screens of scissor area, 2 submits; fences waited 27 times a second for 968 ms in all |
| Threads, % of one core | sound mix 6.9, two Bink threads 5.3 and 5.2, GPU commands 3.5, a guest thread 3.4, main 3.2; CPU total 40 % of 400 |

Not Seoul and not a frame time to compare: the emulated GPU's presenter does not get a swapchain image on NVK in
this build (the base says of `banjo_renderer = "emulated"`: PC only), and each failed acquire costs a tenth of a
second. The console's first real numbers need Renut on deko3d (R3's command buffers, then R4's shaders), or that
presenter mended as a stopgap. `game_data_root` in the settings file comes too late (the folder is asked for before
the file is read): the first launch ended with "--game_data_root was not provided"; the app now takes
`sdmc:/aw-nx/game` when nothing names one.

## Renut on deko3d on the console: the first Seoul numbers (29 November 2026)

The NRO (67.7 MB: Renut's hooks on, deko3d only, the 4,209 captured shaders as GLSL inside) was run with
`tools/switch/loop.sh hw campaign` (branch `switch-dev-loop`, `PORT_KIND=renut`, `--bins`, the pad script by `--set
input_script=`). The loop's 310 s end before Seoul is in play on this build (its first start also registered the two
Install Disc packages), so the Seoul figures are from one more run of 520 s started by hand with the same files
(`D:\recomp\SwitchRebase\hw\run5`: `main.log`, `rex_profile.log`, three screenshots). The Install Disc's packages
have to lie in `dlc/` beside the NRO (`sdmc:/switch/aw-rebase/dlc/...`): with `renut_dlc_folder =
"sdmc:/aw-nx/dlc"` (the old runtime's folder of unpacked files) nothing was registered and the menu said "Insert
Install Disc".

**Provisional: the boot entry was not chosen for the run** (the owner had not confirmed the stock entry; `hoc.kip` is
in `atmosphere/kips`, which entry was booted could not be read). The clocks are the log's.

| | Seen (OLED, in the hand) |
|---|---|
| Clocks read back | CPU 1020.0 MHz, GPU 460.8 MHz, memory 1331.2 MHz, 4 cores |
| Title and menus | 60.0 fps; the render thread 1.1 ms and the GPU 2.0 ms a frame, 35 draws |
| Seoul (the drop pod and the fall), a cold cache | 21 to 26 fps: the render thread 18 to 30 ms a frame, the GPU 17 to 29 ms, 1,000 to 1,650 draws a frame; 16 fps and 4.6 fps in the ten seconds where most shaders were first seen |
| Shaders compiled on the console in the run | 828 by uam, 262 ms each on average, 0 failures |
| Threads in Seoul, % of one core (total 307 of 400) | Renut's render thread (core 1) 59, the game's main thread 45, "Server" 43, Worker2 32, Worker1 25, Worker0 25, the game's Backend 17, two Bink threads 11 each |

So in Seoul the GPU at 460.8 MHz and Renut's render thread are each over a 60 fps frame's 16.6 ms, the GPU by more;
no game thread is at a whole core. Not a measurement against v0.3.0 yet: one run, a cold cache, a broken picture.

### What this build is, and what is open

A first run of Renut on deko3d, not a build to play. The owner's report of this run: the picture badly wrong, 1 to 15
fps at times, rumble always at full strength.

1. **The picture** (the same on the PC under Renut, so not deko3d's): models and props black, red-tinted or with
   coloured noise (`hw/run5/s520.jpg`, `out/pc_runs/rn9/sheet.jpg`), about a capture in five black on the PC. To
   look at first: (a) the constants the model draws write into the stream (`draw.cpp`, DirectConstants): the
   capture may read the device after the scope put its bytes back (the submit worker's setter log), and a group
   that is partly written takes the device's other registers; (b) texture formats first seen in Seoul (guest format
   24, DXN, DXT3A, DXT5A, 8_8) and the "Resolve through a view of format 06 ... not carried over" warning; (c) the
   lit pass's inputs that come from resolves the CPU never reads; (d) the black frames: a Swap whose front buffer
   was not the frame's resolve. Method: lockstep captures of both renderers on the PC (`--banjo_renderer=emulated`
   with the four options against `renut`), one draw group at a time.
2. **Speed**: (a) the 1 to 15 fps are the console compiling shaders at first sight (uam, 262 ms each): make the DKSH
   cache on the PC from the run's `pipeline_list.bin` (`tools/deko3d_variant_cache.py`) and ship it beside the NRO;
   (b) then measure warm at the stock entry; with these figures the GPU (17 to 29 ms) is the first limit, the render
   thread the second: the resolution and the passes of the frame (shadow maps 1024x2048, the 256x150 targets) before
   CPU work.
3. **Shaders** (R4): only what PC runs captured (4,210). The fastfile finder for both discs is not written; one
   vertex shader fails in DXC (`vs_67984546499D1B2A`, the start-up screen's).
4. **Rumble**: not touched. The game's left and right motor values (0 to 65535) are to scale the HD rumble
   amplitudes (low band from the left motor, high band from the right, fixed sensible frequencies), with the Android
   fix's behaviour (mw3-android's rumble fix: a held strength renewed, decreases applied, a pause cancels, a 10 s
   cut-off) and a log line of requested against sent values.
5. **The loop**: `run_hw_renut` stops when a log on the card is open for writing (FTP 450; `NX_FTP_PORT=1` in the
   loop's settings makes it fetch through nxdev), its campaign scenario's 310 s are too short for this build, and
   its pad script is the old runtime's (console commands): a scenario for the base's build is needed.
6. **The PC defaults** (the four options of the emulated path): not made defaults; that path is now only the
   reference for item 1.

## The picture, the shaders of the whole disc, rumble (29 November 2026, later)

**The coloured noise: one shader that did not compile.** `vs_67984546499D1B2A` is the Direct3D library's memory-export
copy (eight float4 a vertex, POSITION0-7, written out through eM0-eM3 twice): the title moves the blocks of its
streamed-image pool with it (aw-recomp's AW-BRINGUP, "The textures"). DXC refused it (POSITION5-7 had no input
location), so every draw with it was dropped: "DRAWS NOT DRAWN ... no host shader" 4,000 to 15,000 in ten seconds of
Seoul, and the textures at a block's new place were whatever memory held. `RENUT_VERTEX_INPUTS_POSITION5_7` is 1 here
(`shader_common.h`). PC: `out/pc_runs/rn9/sheet.jpg` before, `rn10/sheet.jpg` after (no noise, 0 "DRAWS NOT DRAWN").

**Direct shader constants** (`draw.cpp`, DirectConstants): the values the model draws write into the stream now stay
in force until the device sends its own for the group, as the GPU's register file keeps them; before, the draw after
the first ran with the device's stale registers. The pod's soldiers are lit in more captures (`rn11`), but still
darker in some than the emulated path's (`out/pc_runs/ref1/sheet.jpg`): open.

**The flicker** (consecutive presented frames: `--banjo_video_s=215 --banjo_video_frames=240`, `out/strip.py`):

| Run (PC, the pod) | Seen |
|---|---|
| `rn13`, `rn16` (as built, 60 fps) | a frame in 20 to 40 differs for one present (a brighter picture of the scene, or black): `rn13/strip_0.jpg` |
| `rn17` (the same with `banjo_renut_store_cards_verify` and `banjo_renut_fetch_cache_verify`, which slow the render thread; both report 0 differences) | **every frame or two the lighting changes** (the pod's walls lit cyan, then dark red): `rn17/strip_0.jpg`. What the owner saw |
| `rn18` (that and `sasrt_renut_resolve_readback=false`) | steady, but the white wash of no exposure |
| `rn19` (that and `rr6_frames_ahead=0`) | steady at 26 fps, three single frames differ in 240 |
| `rn14` (`banjo_renut_snapshot_deltas=false`), `rn15` (`banjo_fence_waits_exports=true`, `rr6_frames_ahead=0`) | the single frames still differ |

So the heavy flicker is the exposure: the 16x16 luminance resolve reaches guest memory when its frame slot is waited
for (two frames in flight), and with the game a frame ahead of a slow render thread the title reads its two
luminance textures (locked in turn, read-only, `BE56E000` / `BE56F000`) at changing ages. It is not the shadow maps
(their resolves are in order: the two 1024x1024 halves of the 1024x2048 depth destination, never made again). Not
fixed: the fix is to have the read wait for that one readback (the lock of a texture with a readback pending settles
it on the render thread), or `rr6_frames_ahead=0` at its cost. The single differing frames (with every option above)
are not explained. Two front buffers are swapped in turn and each Swap finds its texture.

**R4: the fastfile finder.** `tools/aw_fastfile_shaders.py --iso <Game Disc> --out out/aw_ff_shaders` (its LZX step:
`tools/aw_xmem_lzx.c`, built with `-DLZXD_XMEM_STREAM`): 1,714 fastfiles, 5.5 GB of zones, 130,379 containers,
**20,009 shaders** (1,098 vertex, 18,911 pixel) in 27 s; 4,193 of the 4,210 containers captured in runs are among
them (the others: the library's two and 15 pixel shaders whose asset head the finder does not recognise). A zone's
shaders are all created at its load, so a level's set is its fastfiles'. The format is in the tool's header. Not yet
done with it: the 20,009 through XenosRecomp, uam and the package (the build below still carries the 4,210).

**Rumble.** What the title asks (PC, `--input_rumble_trace=true`, `rn11`): in the drop pod the heavy motor at 65535
for most of the shaking with the light motor falling from 32767, a new pair every frame; so "always at full" was in
part the title's own request, held through the console's stalls. `sdk/include/rex/input/rumble_shaper.h` (mw3-android's
RumbleMotor for two motors: a rise at once, a fall at most every 50 ms, a held speed sent again every 120 ms, let go
10 s after the title last changed it, at rest out of focus) now stands between the title and `hidSendVibrationValues`
on the rumble thread; the amplitude is the speed over 65535 times `input_rumble_gain` (1.0). The log has a line every
10 s of the speeds asked and the amplitudes sent, and every send with `input_rumble_trace`. Test:
`tools\run_sdk_tests.bat rumble_shaper` (0 failed).

### The console after it (OLED, in the hand; the boot entry not confirmed: provisional)

`tools/switch/loop.sh hw campaign` (branch `switch-dev-loop` at `d4d096e9`: the scenario for the base's build, by the
pad alone, 540 s, the last 100 s measured, a picture 8 s before them) now measures Seoul in play: the hotel floor with
the weapon in hand, the walk and the firing. The DKSH cache was made ahead of the run in WSL
(`tools/deko3d_variant_cache.py --generic --list <the PC's and the console's pipeline lists>`: 19,746 variants, 0
failed, 237 s, 192 MB) and put beside the NRO.

| Run | Picture | Window 438 to 538 s | uam compiles in the whole run |
|---|---|---|---|
| `r5warm1` (20261129-132215): the NRO's shader table still without the copy shader (`tools/renut_switch_shader_cache.py` not run again) | coloured noise on buildings and soldiers, "DRAWS NOT DRAWN" up to 2,447 in 10 s (`hw/r5/console_before_play.jpg`) | 20.2 fps, GPU 15.1 ms, render thread 68 ms a frame | 300 (389 ms each), 66 draws waited 30.0 s in all |
| `r5warm2` (20261129-133528): the table made again | **right** (`hw/r5/console_after_play.jpg`), 0 "DRAWS NOT DRAWN" | **22.8 fps** (median 24, slowest tenth 17), GPU 15.3 ms, render thread 23.9 ms a frame, 1,321 draws | 94 (702 ms each), 16 draws waited 5.0 s in all |

Clocks read back in both: CPU 1020.0 MHz, GPU 460.8 MHz, memory 1331.2 MHz, 4 cores. Threads in `r5warm2`'s window,
% of one core (total 302 of 400): the game's main thread 53, "Server" 44, Renut's render thread 43, Worker2 24,
Worker1 21, Worker0 18, Database 17, sound mix 15, XMA 13, Backend 12, two Bink threads 10 each.

So first-sight compiles are **not** 0 yet: the cache has every generic variant (3,149 stages drew with theirs while
their own was read or built in the background) but not the specialised variants of pipelines no list had, and 16
draws still waited for a compile. The console adds what it compiles to the cache and to its pipeline list: a list
taken after a run and put through the tool again closes it for the places played. With the picture right, the GPU
(15.3 ms) is under a 60 fps frame at 460.8 MHz and the render thread (23.9 ms) is the first limit.

Rumble on the console (`input_rumble_trace`): "asked heavy 65535 light 32767; sent low band 1.000 high band 0.500",
"asked heavy 29365 light 15523; sent 0.448 / 0.237", "asked heavy 0 light 2928; sent 0.000 / 0.045": 2,892 sends in
`r5warm2`, in proportion.

**Open, in order:** (1) the exposure flicker (above); (2) the specialised variants (a second pass of the cache tool
with the console's list; then the 20,009 shaders through the package for the other levels); (3) the render thread's
23.9 ms: its per-draw cost at 1,321 draws a frame; (4) the stock boot entry for a measurement that counts, and docked;
(5) the models' lighting against the emulated path in the pod; (6) the loop's report says "names no clocks" for the
base's log (its reader does not find the profile's clocks line).

## Vibration strength, the exposure at the lock, every shader of the disc, and where the frame goes (29 November 2026, evening)

**Vibration** (the owner: far too aggressive, and audible). `input_rumble_strength` (a percentage of the motor speeds
the game asks for, applied on every host in `input_system.cpp`; default 30) is the game menu's **Vibration strength**:
Off 0, Low 15, Medium 30, High 60 (the file takes any 0 to 100; 100 is the game's own), saved like the other rows.
On the Switch the high band (320 Hz, the one that is heard) gets a quarter of the light motor and the light motor
goes mostly to the low band (`RumbleShaper::BandsOf`): the pod's full shake (65535 / 32767 asked) is low band 0.375,
high band 0.0375, where it was 1.0 and 0.5. `input_rumble_trace` logs asked against passed on: PC `s6a` (45 %:
"asks heavy 65535 light 32767 ... heavy 29491 light 14745 to the pads", ratio 0.4497 to 0.4502 over 5,590 pairs),
`fl1` (100 %: unchanged); console `r6a` at 45 % before the bands: "asked heavy 29491 light 14745; sent low band 0.450
high band 0.225". Test: `tools\run_sdk_tests.bat rumble_shaper`.

**The flicker: fixed** (`aw_renut_readback_at_lock`). The 16x16 luminance readback no longer goes to guest memory when
its frame slot is waited for; its texels wait, and the game thread's read-only lock of the texture writes the resolve
of exactly three frames before (the newest whose slot is certain to have been waited: two frames in flight and one
frame ahead), so the age is the same whatever the two threads' pace and nothing is written under the read. Log: "guest
1E56F000 locked in frame 5036 gets frame 5033's resolve", the same distance at lock 10,241 on the console. PC, the pod,
the render thread slowed by the two verify keys: `out/pc_runs/rn17/strip_0.jpg` before (every frame or two the walls
cyan, then dark red), `fl1/strip_0.jpg` after (steady; two single frames in 96 still differ: the unexplained single
frames of the section above, not the exposure). Not looked at on the console frame by frame (a screenshot a run).

**Every shader of the disc.** The 20,009 containers of the fastfile finder with the 17 only runs had captured (20,026)
went through XenosRecomp (PC build 521 s, 0 recompile failures; SPIR-V for deko3d 555 s), SPIRV-Cross and uam in WSL
(20,022 compiled; 4 pixel shaders fail in SPIRV-Cross, "Maximum compilation loops detected", e.g.
`ps_30C6144222B6E8B2`), the optimiser and the package (86 MB of GLSL; the NRO is 202 MB), and the DKSH cache
(`--generic` and the PC's and the console's pipeline lists: 43,937 variants, 0 failed, 569 s, 529 MB beside the NRO).
uam compiles in a whole run of the loop's Seoul scenario: 94 (16 draws waited 5.0 s) with the 4,210 before; 66 (7)
with the same package and one more list; **17 (4 draws, 1.5 s)** in the first run with the full package; **6 (0 draws
waited)** in the second. Not 0: three pipelines' variants were still new in the second run (the console adds them to
its cache and list).

**Textures: nothing wrong with their decoding was found.** The formats the level uses all have a host format in the
console's log (8_8_8_8, 8, DXT1, DXT2_3, DXT4_5, DXN, DXT5A, DXT3A, format 24) and no texture is refused or failed;
the same view on the console (`r6e-full/play.jpg`) and the PC (`out/pc_runs/tx3/captura_027_0326s.png`) shows the
same surfaces. What differs from the emulated path (`ref2/captura_030_0360s.png`): Renut's picture is darker with
harder contrast (the buildings' and the soldiers' shaded sides near black, the hotel's interior walls black on the
PC), which is tone and exposure, not textures; and on the console the first seconds on the roof have the floor at
its low mips (`r6a/play.jpg`, the game's own streaming from the card). The samplers are the game's own (2:1
anisotropy at most). No change made.

### Seoul, warm, on the console (OLED, in the hand; boot entry not confirmed: provisional)

`loop.sh hw campaign`, window 438 to 538 s. Clocks read back in every run: CPU 1020.0, GPU 460.8, memory 1331.2 MHz.

| Run | fps (median, slowest tenth) | GPU ms | render thread ms | draws | uam compiles (draws that waited) |
|---|---|---|---|---|---|
| `r5warm2` (the section above) | 22.8 (24, 17) | 15.3 | 23.9 | 1,321 | 94 (16) |
| `r6a` (vibration strength, the exposure at the lock) | 24.6 (25, 18) | 14.0 | 21.5 | 1,066 | 66 (7) |
| `r6b` (`banjo_renut_stream_cache_mb=384`) | 22.5 (21.5, 15) | 16.2 | 25.6 | 1,536 | 38 (2) |
| `r6c` (`banjo_system_core=2`: the game's threads on core 3 too) | 23.2 (21.5, 17) | 17.9 | 28.0 | 1,347 | |
| `r6e` (the full package, first run) | 26.4 (25.5, 20) | 15.1 | 20.0 | 1,143 | 17 (4) |
| **`r6f` (the same, warm)** | **25.2 (25.5, 19)** | **14.4** | **20.6** | **1,280** | **6 (0)** |

The scenario does not play the same frames twice (1,066 to 1,536 draws in the window), so differences of 2 fps
between runs are not a result. Threads in `r6f`'s last intervals, % of one core: main 52 to 56, Server 32 to 48,
Renut's render thread 39 to 44, the three Workers 15 to 24 each, Backend 19, Database 16; all four cores 252 to
312 % of 400, core 3 (the system core) half idle.

**Where the frame goes** (`r6d`, `switch_profile_stacks=true`). At 24 fps a frame is 42 ms, of which the GPU works
14 to 15 and the render thread is on a core 38 % of the time (16 ms; 62 % of its samples wait in the kernel): the
game thread waits for the renderer 3 to 6 ms a second. The frame is the game's own: the main thread (52 to 56 % of a
core, 22 ms a frame) and Server (46 %, 19 ms), whose busy time adds up to the frame. Both are flat over the
recompiled code (no address above 2 % of a thread's samples); what is not guest code: the main thread stands 11.2 %
of its samples in the event's mutex inside `NtSetEvent` (`PosixEvent::Set`), 3.9 % in the object table's mutex
(`ObjectTable::LookupObject`) and 1.7 % in `NtClearEvent`'s, the Server 4.7 %, 2.6 % and 3.4 %: Horizon hands a
released mutex to the thread that waits for it, which has no core yet. `thread_event_noop_lockfree` (a Set of a
signalled event and a Reset of an unsignalled one take no mutex) is in the tree, off by default: it compiles for the
console but has not run there yet (the A/B is staged: `hw/bins_ab/aw-rebase-ab.nro` and `hw/loop/loop_ab.json`, which
installs under `sdmc:/switch/aw-rebase-ab`, with `--set thread_event_noop_lockfree=true` against `false`, and
`--set global_lock_spin=2000` for the object table's lock).
The render thread's own top is the vertex conversion (`ExpandElement<2>`, `ConvertVertices`, `memcpy`,
`PagesClean`: about 34,000 draws in 10 s convert their range again because the stream was "written lately", and
15,000 to 137,000 copies in 10 s are refused at the stream cache's cap, at 128 and at 384 MB alike).

**Open toward 60, in order:** (1) the game's two threads: 41 ms of main and Server a frame against 16.6; the
mutexes above first, then the recompiled code itself (2.5 times too slow at 1020 MHz, flat); (2) the render thread's
vertex conversion of streams written every frame; (3) the picture's tone against the emulated path, and the single
differing frames; (4) the four shaders SPIRV-Cross refuses; (5) a run on the stock boot entry, and docked.

## The game's threads: locks, the register diet, and what the PC profile shows (29 November 2026, night)

**How often the game asks the kernel** (PC, `--banjo_diag_runtime_census=true`, the loop's Seoul script, 545 s,
cumulative): `NtSetEvent` 15.4 million calls, `KeTlsGetValue` 10.0 million, `NtWaitForSingleObjectEx` 7.0 million,
`NtClearEvent` 4.5 million, `KeDelayExecutionThread` 1.6 million; in play 31,900 events set, 9,400 waits and 50,600
handle lookups a second. Of the single-object waits 2.63 million were polls (no timeout), 2.34 million of them timing
out. On the console (`r6d`, `r7-1A`) 23,100 signals a second found nobody blocked and 26,900 handles were looked up.

**What was changed** (both exact, both on):

1. `kernel_handle_lookup_shared`: the handle table's own lock is a one-word reader-writer lock
   (`rex/thread/shared_spin_lock.h`) and lookups take its reader's side, so they wait only for a handle being added or
   removed, never for each other, and nobody sleeps in the kernel for it. Test: `tools\run_sdk_tests.bat shared_spin`
   (exclusion, the table's retain against removal and reallocation: 0 failures in 40 million lookups).
2. `thread_event_noop_lockfree`: an event's calls that change nothing take no mutex: a Set of a signalled event, a
   Reset of an unsignalled one, a wait on a signalled manual-reset event, a poll of an unsignalled one. Test:
   `tools/test_address_event.cpp` (every test with the key off and on, a queue fed by four producers, a manual-reset
   handshake under polling threads: ALL OK). On the console the signals that find nobody blocked fall from 23,100 to
   690 to 960 a second with it: almost every Set the game makes is of an event that is signalled already.

**On the console** (`loop.sh hw campaign --abba`, one NRO `81ce5ad397`, the keys off (A) and on (B); OLED in the
hand, CPU 1020.0, GPU 460.8, memory 1331.2 MHz read back in every run; boot entry not confirmed: provisional):

| Run | fps (slowest tenth) | GPU ms | render thread ms | draws | main / Server, ms of CPU a frame | all threads, % of 400 |
|---|---|---|---|---|---|---|
| `r7-1A` | 25.2 (18) | 14.0 | 19.8 | 1,136 | 20.4 / 16.1 | 296 |
| `r7-2B` | 24.3 (18) | 16.7 | 23.9 | 1,680 | 23.2 / 17.7 | 312 |
| `r7-3B` | 26.1 (20) | 15.5 | 21.5 | 1,311 | 21.8 / 16.5 | 312 |
| `r7-4A` | 24.9 (19) | 15.7 | 23.2 | 1,330 | 21.2 / 16.6 | 310 |

A 25.05 fps, B 25.20: **the same** (a run differs from itself by 1.8). The locks were time lost by single threads,
not what limits the frame: the three game cores are full either way (about 300 % of 400 with the system core half
idle), so the frame is the sum of the work of main, Server, the three Workers, Backend and Database. Less work is
what raises it.

**The register diet** (`app/renut_config.toml`: `non_volatile_as_local`, `elide_lr_stores`,
`non_argument_as_local`). The tree ran without them: every function saved and restored its callee-saved registers
through the `__savegprlr` / `__restgprlr` helpers and kept every register in the context. The audits, on scratch
code (`out/audit`, not committed):

| Check | Result |
|---|---|
| `read_before_write.py --noreturn=826D6ED0`, code generated with `non_volatile_as_local` | 27 functions, all setjmp (`sub_826D7240`) and its callers saving CR / XER / CTR into the jump buffer; no split piece reads its parent's registers, so no `share_registers` |
| `non_argument_audit.py --noreturn=826D6ED0`, code without the options | ENTRY 1,041 (218 save / restore helpers; 816 unwind funclets and stack helpers reading r12; `sub_82610184` taking r11; six resamplers reading v57 to v63), RET 1 (`sub_826EC9F0`): 824 functions in `config/renut_nonarg_keep.toml` |
| The same with the options (`--with-option`) | 29,475 functions localize them; HANDOVER 15, all of them calls of setjmp's callers, whose saves of r0, r11, r12 and f0 into the jump buffer count as reads (registers no value crosses a call in) |
| `read_before_write.py` with all three | the setjmp lines and 7 more: `subfe rN,rN,rN` and `xor rN,rN,rN` (the value does not matter), the resampler `sub_826759D8`'s shift register (v29), and `sub_826ED494`, one instruction of the C runtime's exception dispatch |
| The link register's readers | 20,954 prologue saves, setjmp, longjmp, and five exception helpers of the C runtime that the runtime never runs |

v64 to v127 stay in the context, as in the base. PC: both renderers play Seoul with it (`out/pc_runs/ex1`, `ex2`,
`tn4` to the hotel floor). Console, the same scenario (`r7-diet`, NRO `f2c78ff078`): **28.3 fps** (slowest tenth 21),
GPU 15.9 ms, render thread 23.2 ms, 1,383 draws; main 19.4 ms and Server 13.8 ms of CPU a frame.

**The PC profile** (`--banjo_pc_profile_s=10`, Seoul in play, 90 s, all threads; before the diet; the renderer did
not start in that run, so it is the game's threads only): 17.0 % of the busy samples are inside
`NtWaitForSingleObject` and 3.0 % in `NtDelayExecution` (the polls above), the ten hottest guest functions hold 28.7 %
(`sub_825B9BD8` 4.7, `sub_8259B330` 4.6, the Worker loop `sub_825E1AB0` 4.3, `sub_822CC380` 3.1, `sub_825B9928` 2.8,
`sub_825BA7E8` 2.6, `sub_8272FD70` 2.2, `sub_8264C168` 1.6, `sub_82737188` 1.4, the vector save helper `sub_826D5100`
1.4), the first hundred 53 %. The same functions lead on the main thread, the Server and the Workers: the frame's
work is the job system's, run by whichever thread waits. `tools/pc_hot_bulk.py` takes 1,286 functions of that profile
as machine copies (`out/pf1_bulk.txt`); no list is written yet (`app/src/cpu/hot/*.txt` are empty), and by the base's
rule a hand-written native needs a console profile of a build whose copies are in.

**The build.** Every NRO so far was `-O3` without link-time optimisation and without a profile
(`BANJO_SWITCH_LTO=OFF`, `BANJO_PGO` empty).

**The picture's tone is not a conversion fault.** Against the emulated path with the same pad script
(`out/pc_runs/ex1` and `ex2`): the studio movies, the menus, their backdrops and the Exo Type card are the same
(the title screen's mean luminance 58.1 against 58.0). The game loads its display ramp twice at start, the second
time the identity (`banjo_renut_game_gamma`: "[64]=255 [128]=513 [255]=1023"). With the textures' gamma decode off
(`sasrt_renut_texture_signs=false`, `tn5`) or the gamma target's encode off (`halo3_renut_target_gamma_bias=false`,
`tn6`) the pod is no nearer the reference, and neither is it with the view-sync keys
(`dmc_renut_view_sync_write_seq`, `blur_renut_edram_inherit`, `deadpool_edram_inherit_view_sync`: `tn1` to `tn4`; the
warning "Resolve through a view of format 06 of EDRAM last drawn as 06" stays). What differs is inside the level:
the soldiers in the pod and the city's buildings get less light than in the emulated path (`ref1/sheet.jpg`,
`ref2/sheet.jpg` against `rn21`, `tn4`), the exposure then opens and the sky burns out, and single frames come out
white. The lighting's inputs are the place to look (the models' constants written into the command stream, the
sun's shadow map), one draw group at a time. No change made.

**The diet again, with the sampler's stacks** (`r7-diet-stacks`, `switch_profile_stacks=true`): 27.4 fps (slowest
tenth 20), GPU 15.7 ms, render thread 22.9 ms, 1,326 draws; main 19.4 ms and Server 14.0 ms a frame. So two runs of
the diet at 28.3 and 27.4 against 25.05 and 25.20 without it. With that build's ELF
(`tools/profile_by_thread.py`, `hw/builds/f2c78ff078/renut.elf`): the main thread is 92 % generated code and 7.8 %
host code, its top `sub_8259B330` 9.3 %, `sub_825B9BD8` 4.6 %, `sub_826D5300` 3.6 % (a vector save helper: v64 to
v127 are still saved through it), `sub_825E15D0` 3.3 %; the Server `sub_8259B330` 4.4 %, `sub_82442C78` 3.5 %,
`sub_8252D4F0` 3.5 %, `sub_82366480` 3.4 %. 20 % of the main thread's samples and 38 % of the Server's wait in the
kernel. Renut's render thread: `FastDrawLocked` 15.9 %, `ConvertVertices` 8.5 %, `PagesClean` 6.0 %, the hash 5.4 %,
`memcpy` 5.4 %, `FillTextures` 5.4 %.

**Not finished then** (done in the next section): link-time optimisation and a profile, and the machine copies.
(3) The lighting above is still open.

The PC's Direct3D 12 device was refused several times this evening ("D3D12 device creation failed", the emulated
path's "Failed to create a Direct3D 12 feature level 11_0 device") and given the next time: a run whose folder has no
picture is to be run again. The Switch build folders are on D: now (`D:\recomp\SwitchRebase\wslbuild`,
`sw_build7.sh`): the WSL disk is on C:, which the builds had filled.

## Less CPU work a frame: LTO, a profile from the console, machine copies, cores (30 November 2026)

**The LTO NRO's "startup stop" was the build's options, not LTO.** `sw_build7.sh` configured a new folder with
`-DKATAMARI_RENUT_HOOKS=OFF -DREXGLUE_SWITCH_NVK=ON` (the first Switch build's line), so the LTO folder and the
instrumented one had none of Renut's hooks: the game's own `D3DDevice_Swap` (`820D9030`) ran and its GPU wait
(`820DE698` → the poll `820DF6B0`) never ended, the Backend thread slept 9,700 times a second, the main thread
polled in `sub_825C4058` (console stall dump `hw/r8/ltodiag3`, `banjo_stall_watch_quiet_seconds=10`: the guest
waits and the stacks, named with the build's ELF). Both event keys off changed nothing. The script now configures
`-DKATAMARI_RENUT_HOOKS=ON -DREXGLUE_SWITCH_NVK=OFF`, builds with 4 jobs (the PC ran out of memory at 24), and
`TREE=` builds from a second copy of the tree. The shader package the NRO embeds is on D: now
(`/root/nx/aw-shaders` is a link to `D:\recomp\SwitchRebase\wsl-aw-shaders`).

**How the runs are compared.** The loop's measured window (seconds 438 to 538) is free play: the pad script is
timed, so a faster build stands somewhere else and the window's draws (1,050 to 1,430) and GPU time (14 to 23 ms)
differ from run to run, and one run met 44 shader compiles and the system's boost clocks (1963.5 / 76.8 MHz in one
report). The same build gave 25.6 and 33.4 fps there. **The scripted part of the level (the pod, the fall, the first
street: profile reports 16 to 43, 150 s to 430 s) plays the same frames in every run** and repeats within 0.6 fps:
that is what the tables below give (`hw/tools/seq8.py`; `hw/tools/run8.py` runs several builds or settings in a
row through the loop's runner). OLED in the hand; CPU 1020.0, GPU 460.8, memory 1331.2 MHz read back in every
report of every run below; boot entry not confirmed: provisional.

| Build (runs) | fps, scripted part | fps, its slow stretch (reports 33-43) | main / Server / 3 Workers / render thread, ms of CPU a frame | GPU ms | all threads, % of 400 |
|---|---|---|---|---|---|
| `f2c78ff078`, -O3 (A: 3 runs) | 25.6, 25.1, 26.2 | 22.8, 23.3, 23.0 | 21.5 / 16.0 / 28.0 / 27.9 | 21.6 | 308 |
| `c9fb3db8e2`, LTO (B: 5 runs) | 25.7, 26.2, 26.3, 26.7, 25.8 | 23.8, 23.6, 24.1, 24.0, 24.2 | 21.3 / 15.9 / 27.3 / 26.7 | 21.5 | 308 |
| B, `switch_thread_cores=Server=0x8` (S: 2 runs) | 29.4, 29.7 | 26.6, 25.8 | 21.5 / 14.3 / 30.8 / 28.2 | 22.5 | 367 |
| `c9fb3db8e2-pgo`, LTO and the console's profile (P: 2 runs) | 31.4, 30.7 | 31.0, 30.3 | 19.3 / 14.2 / 22.8 / 17.2 | 23.8 | 300 |
| P, `switch_thread_cores=Server=0x8` (2 runs) | 32.4, 32.7 | 30.0, 29.5 | 19.9 / 12.8 / 30.3 / 22.9 | 22.4 | 369 |
| P, `banjo_system_core=2` (2 runs) | **32.7, 33.5** | 33.3, 34.5 | 18.7 / 14.8 / 26.8 / 19.7 | 22.0 | 352 |
| `copies-pgo`: P's tree with the machine copies, its own profile, `banjo_system_core=2` (2 runs) | **34.5, 33.5** | 36.2, 31.3 | 18.6 / 14.7 / 25.3 / 19.9 | 22.9 | 349 |

The orders were A B B A (`r8-lto`), B S S B (`r8-core`), B P P B (`r8-pgo`), and the two core settings on P as
S C C S (`r8-pc`, runs of 452 s). One more run of B (`r8-core-4`) gave 28.0 and is left out of the row: nothing
explains it. The figures of every run: `hw/r8/scripted_part.md`.

1. **LTO alone: +2 %** (26.1 against 25.6), inside what two runs differ by.
2. **LTO and a profile: +19 % over LTO, +21 % over -O3** (31.05 against 26.1 and 25.6). The instrumented NRO played
   the loop's whole scenario once (24.3 fps while counting; `banjo_pgo_1.stream`, 5.7 MB, 518 objects' counts), merged
   in WSL (`sw_pgo_merge.sh`: `gcov-tool merge-stream` and `tools/pgo_summary.py`; `tools/pgo_merge.py` names the
   Windows gcov-tool), and the use build's log has no profile mismatch. Renut's render thread gained most (27 to
   17 ms a frame), the Workers 16 %, main and Server 9 to 10 %.
3. **The kernel calls are not where the game threads' time is** (the console's sampler, `r7-diet-stacks` with its
   ELF, `hw/r8/diet-stacks/by_thread.txt`): the main thread is 92 % generated code and 7.8 % host code, of which the
   largest are Renut's recording (`NewOp` 1.4 %, `DifferingChunks` 0.7 %); `ObjectTable::LookupObject` is 0.8 %, and
   no event, wait or export thunk is above 0.5 % on any game thread. With the two lock changes of the section above
   the 15.4 million `NtSetEvent` calls are a load and a return each. Nothing changed here.
4. **Machine copies** (`app/src/cpu/hot/localized_bulk.txt`: 775 functions of the console profile and 674 more of
   the PC profile, `tools/switch_hot_bulk.py --min-samples 1 --merge`, then `tools/post_codegen.py`: 1,449 copies in
   12 shards). Checked on the console, not on the PC (the PC build was stopped for the machine's memory): the guard
   build (`-DSASRT_HOT_GUARD_FORMS=ON -DSASRT_HOT_IN_PLACE=OFF`) through the loop's scenario with
   `banjo_hot_guard_calls=4000 banjo_hot_guard_period=64` (`r8-guard`, 8.8 fps): 1,268 of the 1,449 reached,
   9,460,993 calls compared, **5 differences**, each marked `off` in the list (they stay generated code):
   `sub_825B9BD8` and `sub_825BB460` (a stored byte 0x7F against 0xFF: a NaN's sign), `sub_825B7168` (r4 0x7187
   against 0x5187), `sub_822D7360` and `sub_82596C88` (the word at `0x832F14F8`). The cause of none was looked
   at; `sub_825B9BD8` is the second hottest function. 181 copies were not reached by the scenario and are
   unchecked. The in-place NRO's log: "1444 copies are their generated functions, 5 marked off". With a profile
   of its own (the instrumented NRO with the copies played the scenario again: 20.9 fps while counting, 7.6 MB)
   and `banjo_system_core=2`: 34.5 and 33.5 against P's 32.7, 33.5 and, between those two runs (`r8-cp`), 30.7:
   **34.0 against 32.3, +5 %**, with three runs of P spread over 2.8, so not settled.
5. **Cores.** The process has four cores; the system core (3) is two thirds idle. The Server thread alone on it
   (`switch_thread_cores=Server=0x8`) gave +13 % on the LTO build (29.55 against 26.1) and +5 % on the profiled one
   (32.55 against 31.05); every game thread allowed there (`banjo_system_core=2`) +7 % on the profiled one (33.1),
   with the slow stretch at 33.9 against 30.65. So the game threads do wait for a core. `banjo_system_core = 2` is
   the compiled-in default from here (`app/katamari_switch_defaults.toml`); the earlier single run of it in free
   play (`r6c`, 23.2 against about 25) was not a measurement of it.

**Where the frame is now** (`c9fb3db8e2-pgo`, the scripted part, 31 fps = 32 ms a frame): the GPU works 23.8 ms of
it at 460.8 MHz (the scripted part is heavier for it than the free play: 14 to 16 ms there), the render thread
17.5 ms, main 19.4 and Server 14.2 ms. For 60 all four have to come under 16.6: the GPU is now the furthest (the
scene's resolution and passes: shadow maps, the post chain), then main and Server together.

### The builds put on the console (the line at the bottom of the screen for the first two minutes)

| Line | File on the card | What it is |
|---|---|---|
| `AW Rebase (test) switch build e11a31acaa 2026-11-29` | `sdmc:/switch/aw-rebase/aw-rebase.nro` until the evening | SwitchRebase6's: vibration strength, the exposure at the lock, the full shader package |
| `... switch build 81ce5ad397 2026-11-29` | `aw-rebase-ab.nro` (measured only) | the handle table's reader-writer lock and the events' no-mutex calls, both with keys; its LTO folder had no Renut hooks (the next section) |
| `... switch build f2c78ff078 2026-11-29` | `aw-rebase-ab.nro` (measured), then `aw-rebase.nro` | the same and the register diet: 28.3 and 27.4 fps in Seoul against 25.1 |
| `... switch build d13956174d 2026-11-29` | `aw-rebase-ab.nro` (to be played for the profile) | instrumented for PGO: slower, not for playing |
| `... switch build c9fb3db8e2 2026-11-29` | `aw-rebase-ab.nro` (measured only) | LTO alone |
| `... switch build c9fb3db8e2-pgo 2026-11-30` | `aw-rebase-ab.nro` (measured only) | LTO and the console's profile: 31.05 fps in Seoul's scripted part against 25.6 |
| `... switch build c9fb3db8e2-copies 2026-11-30`, `c9fb3db8e2-copies-gen` | `aw-rebase-ab.nro` (the guard run; played for the profile) | the machine copies' guard build, and their instrumented build: not for playing |
| **`... switch build copies-pgo 2026-11-30`** [the line was not read off the screen] | **`sdmc:/switch/aw-rebase/aw-rebase.nro`** (SHA-256 `c614b84b0a7fdc0d…`), `aw-rebase-ab.nro` deleted | the tree of the commit after `c9fb3db8` (1,444 machine copies in place), LTO and its own profile; `banjo_system_core = 2` added to the card's `katamari.toml` (this NRO's compiled-in default is still 1): 34.0 fps in Seoul's scripted part |

## The copies checked, the GPU by pass, and where the game threads wait (30 November 2026, SwitchRebase9)

Test builds and their own shader cache now live in `sdmc:/switch/aw-rebase-ab/` (a copy of the 531 MB DKSH cache;
the Install Disc's packages are read from the other folder with `renut_dlc_folder = "/switch/aw-rebase/dlc"`: with
the `sdmc:` prefix the path is taken as relative and the menu says "Insert Install Disc"). OLED in the hand; CPU
1020.0, GPU 460.8, memory 1331.2 MHz read back in every report; boot entry not confirmed: provisional.

**How runs are compared from here** (`hw/tools/seq9.py`). The section above took seconds 150 to 430 as "the same
frames in every run". They are not: the pod's lever prompt repeats a different number of times, so the hatch opens
263 to 373 s in (twice it never opened in 540 s). The figures below are by the level's own events in the log: **pod**
= 13 to 123 s after the first open of `drop_pod_glass_reboot.bik`, **fall** = 50 s from
`drop_pod_glass_evacuate.bik`, "both" weighted by time. The earlier runs read this way: `copies-pgo` 33.7 and 33.5,
`c9fb3db8e2-pgo` 32.1 (and 33.7 with the Server on core 3).

### The machine copies: which are verified

The PC verify was not run (no PC host build: the console guard covers the same hooks). Two guard runs of the loop's
scenario with `banjo_hot_guard_calls=4000 banjo_hot_guard_period=64 banjo_hot_bulk_lines=true` (a line per copy):

| Run | Build | Reached | Calls compared | Result |
|---|---|---|---|---|
| `r9-guard` | SwitchRebase8's guard ELF (1,449 hooks) | 1,255 | 9.36 M (5.70 M more up to their first outside call) | the same differences as `r8-guard` but `sub_82596C88` (4 of the 5); 194 copies not reached |
| `r9-guard2` | `1c-guard` (commit `d6e7c837`'s tree: 1,247 on) | all 1,247 | 10.36 M (6.07 M more up to their first outside call) | **0 differences**; 1,392 stored NaNs differing in sign only |

1. **`sub_825B9BD8` and `sub_825BB460` are back on.** Their difference was the default NaN's sign in four stored
   lanes (`7fc00000` against `ffc00000`, read off the log: the guard now prints the words). A copy is the function's
   own statements; the sign of a NaN an operation makes is the compiler's choice (`vnmsubfp` folded or not), which
   the base's guard already takes as the same in registers (`banjo_cpu_verify_nan_sign`). The memory compare now
   does too, for a 4-byte word at a 4-byte address that is a NaN in both (`banjo_hot_guest.cpp`); every other byte is
   compared as before. With it `sub_825B9BD8` compared 5,140 calls and `sub_825BB460` 14,421 without a difference.
   It matters: marked off, `sub_825B9BD8` alone was 15.8 % of the main thread's samples, 12.7 % of the Server's and
   21 to 35 % of each Worker's (`hw/r9/gpuprof/by_thread.txt`).
2. **Off (they stay generated code): 204 of 1,449.** The 3 of `r8-guard` whose difference is real or unexplained
   (`sub_825B7168`, `sub_822D7360`, `sub_82596C88`), 194 the scenario never reaches (unchecked, so not trusted), and
   7 whose stores before their first outside call differed once or twice (`sub_826ABFC0`, `sub_826AC700`,
   `sub_822D58B8`, `sub_8259A180`, `sub_82454570`, `sub_825E1F40`, `sub_825E2260`: a stack byte or a shared counter;
   the guard does not act on these, the list now does).
3. **On: 1,245**, each reached by `r9-guard2` with no difference. What that does and does not show: 869 of them had
   whole calls compared (registers and every stored byte); the other 376 only make calls the guard cannot repeat
   (they call outside themselves), so for those the stores up to the first such call were compared and the rest of
   the function was not. That is the limit of the base's guard, on the PC as here.

### The GPU by pass (`renut_gpu_profile=10`, `copies-pgo`, 150 to 430 s, ms a frame)

| Work | ms | Draws a frame | With `msaa_level=1` |
|---|---|---|---|
| The scene, 1024x600 with the game's own 2x MSAA | 11.1 | 1,085 | 10.2 |
| The 1280x720 target (the composite and the HUD) | 4.0 | 6 | 4.8 |
| Quarter-size passes, 256x150 | 2.1 | 6 | 2.3 |
| Depth resolves | 1.8 | | 1.1 |
| Sun shadow maps, 1024x2048 and 512x2048 | 1.35 | 327 | 1.4 |
| Colour resolves | 1.05 | | 0.74 |
| Present and overlays, 16x16 luminance, uploads | 1.0 | | 0.9 |
| **All** | **22.4 to 22.7** | | **21.5** |

By pixel shader (`banjo_renut_diag_gpu_shaders`, `hw/r9/shaders`): the largest single item is **one full-screen draw
with `ps_C27125024F8A4212` into 1280x720, 4.7 ms each time it is drawn** (0.7 times a frame over the window: the
game's final composite, 16 fetches inside a translated loop); then the scene's blended `ps_CE2A43BE7C0FE99A` (1.7 ms,
123 draws), the depth-only draws (1.0 ms, 218 draws), `ps_CA2870385FCAB6BB` (0.9 ms), and three quarter-size passes at
0.5 to 0.6 ms a draw. The shadow maps are 1.3 ms: not where the time is.

`msaa_level = 1` (the scene single-sampled; the same view before and after: `hw/r9/gpuprof/play.jpg`,
`hw/r9/shots/msaa1_play.jpg`, no difference seen at the screenshot's size, edges not compared) took the GPU from 24.9
to 22.0 ms in pod + fall and the frame rate from 33.4 to 34.0, one run: **the GPU is not what limits the frame
now**, so it is not made the default. No option that keeps the picture and cuts a pass was found; the composite's
shader and the scene's fill are the game's own work at this resolution.

### The game threads: what the profile of `copies-pgo` shows

Main 18.6, Server 14.5, the three Workers 25, Renut's render thread 20 ms of CPU a frame, the GPU 25 ms, and a frame
takes 30 ms: no thread is busy for a whole frame. Hottest generated functions (main / Server, % of the thread's
samples): `sub_825B9BD8` 15.8 / 12.7 (item 1 above), `sub_825E15D0` 5.2 / -, `sub_825BA7E8` 4.8 / 4.3,
`sub_8259B330` 4.2 / 2.4, `sub_825B9928` 3.2 / 2.5, `sub_82366480` - / 4.5, `sub_822CC380` - / 4.4, `sub_82442C78`
- / 3.8 (not a copy). Worker2 is 37.5 % in the job loop `sub_825E1AB0` itself. Renut's render thread: `ConvertVertices`
22.7 %, `FastDrawLocked` 13.5 %, `memcpy` 9.2 %, `PagesClean` 7.2 % (62,000 stream ranges in 10 s converted again as
"written lately").

**The threads lose time waiting, not working.** With the stack sampler on (`switch_profile_stacks`, which pauses
and resumes one game thread every millisecond) the same NRO gave 37.1 and 37.6 fps against 33.4 (33.6, 33.2, 32.9),
with the same ms of CPU a frame per thread and 392 % of 400 used instead of 345; at one thread every 4 ms
(`switch_profile_stacks_ms=4`) 35.8. The GPU profile alone does not do it (32.9, 33.8). So a thread that is ready
waits behind another of its priority, and being paused and resumed puts threads back in the queue sooner
[INFERENCE: the mechanism was not isolated]. Each Worker also sleeps about 200 times a second in sleeps of "up to
1 ms" that last 1.7 ms. Tried: `switch_yield_backoff = false` 32.4 (no gain); raised priorities for the frame's
threads (`switch_thread_priorities`: main and Server 0x39, Workers and Backend 0x3A) **hung the game at the pod**
(the log stops there): not to be used.

### The verified build, measured (`dd1ef87b`: 1,245 copies in place, LTO, its own console profile)

A B B A on the one NRO, A = as built with `banjo_system_core=2`, B = the same and `switch_profile_stacks=true`
(`hw/r9/final_abba.md`; the hatch never opened in the third run, so its "both" is missing and the pod is compared):

| | pod fps (slowest report) | pod + fall fps | main / Server / Workers / render ms a frame | GPU ms | CPU % of 400 |
|---|---|---|---|---|---|
| `copies-pgo` (SwitchRebase8's, 1,444 copies of which 199 unverified), 3 runs | 35.5, 35.1, - | 33.6, 33.2, 32.9 | 18.9 / 14.7 / 25.3 / 20.2 | 24.9 | 345 |
| A: `dd1ef87b` | 34.5 (32), 35.2 (32) | 32.8, 33.5 | 19.0 / 14.6 / 25.1 / 19.9 | 25.3 | 343 |
| B: `dd1ef87b`, sampler on | 38.5 (31), 39.4 (32) | 37.2, - | 18.4 / 14.6 / 26.3 / 21.2 | 25.0 | 391 |

The verified build is the same speed as the one it replaces (33.15 against 33.2): `sub_825B9BD8` as a copy did not
make the main thread cheaper. With the sampler +11.8 % in the pod (38.95 against 34.85). The sampler is a profiler
used as a stopgap (it writes `logs/rex/rex_profile.log`): the card's `katamari.toml` has the line, the NRO's default
is unchanged. The proper form is a small thread that does the re-queueing alone, once the mechanism is known.

**Next, in order:** (1) why a paused-and-resumed thread runs sooner (the 0x3B round-robin, the Workers' 1.7 ms
sleeps, the record lock `RecordMutex::lock` that main, Server and the Workers all stand in), and a re-queue without
the profiler; (2) the GPU: the composite `ps_C27125024F8A4212` (4.7 ms a draw) and the scene's fill, which need the
resolution (`banjo_renut_render_height_handheld` works only once the composite is listed in
`banjo_renut_smaa_after_ps`) or the game's own post settings, both picture changes for the owner to choose;
`msaa_level = 1` is 2.9 ms; (3) the render thread's vertex conversion of streams "written lately" (about 39 % of
its samples); (4) the 3 differing copies' causes, and a longer scenario for the 194 unreached.

### Changelog of the builds on the console (continued)

| Line | File on the card | What it is |
|---|---|---|
| `... switch build 1c-guard 2026-11-30` | `aw-rebase-ab/aw-rebase-ab.nro` (the guard run) | the guard build of `d6e7c837`'s tree with the stored-NaN rule: not for playing |
| `... switch build d6e7c837-gen 2026-11-30` | the same file (played for the profile) | instrumented, 1,247 copies in place: not for playing |
| **`AW Rebase (test) switch build dd1ef87b 2026-11-30`** (read from the run's log, `[build]` line; not off the screen) | **`sdmc:/switch/aw-rebase/aw-rebase.nro`** (SHA-256 `8173e28ef7d6a120…`); the same file is `aw-rebase-ab/aw-rebase-ab.nro` | 1,245 guard-verified machine copies in place, LTO and its own profile (`r9-train`); the card's `katamari.toml` has `banjo_system_core = 2` and now `switch_profile_stacks = true`: 37.2 fps in Seoul's pod + fall against 33.2 |

## The sampler's "+12 %" was the report's own arithmetic; where the cores go; three exact cuts (30 November 2026, SwitchRebase10)

OLED in the hand; CPU 1020.0, GPU 460.8, memory 1331.2 MHz read back in every report; boot entry not confirmed:
provisional. Test builds in `sdmc:/switch/aw-rebase-ab/`.

### The stack sampler never made the game faster

The profile report (`rex_profile.log`) divided the frames and each thread's CPU time by the time from the end of
one report to the start of the next, while both counters ran through the report's own writing: 0.25 s of every 10 s
normally, **1.3 s with the stack sampler on** (it sorts and writes the samples). So "fps" and "CPU %" were 2.7 % too
high in every report, and 13 % too high with the sampler: 47 reports in 538 s instead of 53. The renderer's own
10 s lines (`[renut] 10.0 s: N game frames`, counted by the render thread) of SwitchRebase9's four runs:

| Run | Sampler | fps, the profile report | fps, the renderer's lines (pod) | "CPU % of 400" |
|---|---|---|---|---|
| `r9-final-1` | off | 34.5 | 34.0 | 337 |
| `r9-final-2` | on | 38.5 | 34.4 | 393 |
| `r9-final-3` | on | 39.4 | 33.4 | 394 |
| `r9-final-4` | off | 35.2 | 34.8 | 343 |

34.4 against 33.9: nothing. The same NRO with the sampler's pause and resume alone (`switch_requeue = 2`, new)
gave 34.6 against 34.7. The report now takes its interval from one reading of the counters to the next
(`switch_perf.cpp`; after the fix 54 reports in 537 s and 36.3 against the renderer's 36.8). **Every fps figure of
the sections above read from the profile report is 2.7 % high** (the sampler rows 13 %); the comparisons between
builds stand, the sampler rows do not. From here the frame rate is the renderer's (`hw/tools/seq10.py`,
`fps10.py`); the threads' ms a frame were ratios of two figures inflated alike and stand.

### Where a thread's time goes when it does not run (`switch_wait_stats`, new)

Every kernel call a thread can block in is wrapped at the linker (`svcWaitForAddress`, the condition variable's
wait, `svcArbitrateLock`, `svcWaitSynchronization`, `svcSendSyncRequest`, `svcSleepThread`): per thread and kind
the calls, the time inside, how long after the signaller's stamp on the same address (or after the due time of a
sleep or a timed-out wait) the thread ran again, and what is left of the second after its CPU time and its time
inside calls: ready, no core. And every core's idle time (the profiler thread visits each core once a report).
The pod, `1903213b` (the build of the section above with the wraps), ms of each second (`hw/tools/waits10.py`):

| Thread | running | inside calls | of it late after the wake or the due time (worst) | ready, no core |
|---|---|---|---|---|
| Main | 654 | 77 | 26 (12 ms) | 270 |
| Server | 496 | 275 | 127 (26 ms) | 229 |
| Worker0, Worker1 | 240, 245 | 637, 624 | 452, 438 (31 ms): 195 sleeps a second each, 1.7 ms late each | 123, 132 |
| Worker2 | 332 | 516 | 282 | 151 |
| Backend | 210 | 376 | 155 | 414 |
| Database, the two Bink threads, the sound mix | 118, 99, 98, 70 | | 287, 69, 89, 100 | 32, 19, 15, 17 |

Wake-ups a second later than 3 ms: events 139, condition variables 175, mutexes 38, sleeps 242. **The cores are
not idle while this happens: each of the four is 0.2 to 2.4 % idle in nine of the pod's twelve reports and 4 to
10 % in three** (`cores idle:` in the report, `r10-fb-3`); the process has 340 to 350 % of 400 and the system's
own processes the rest. So there is no lost wake-up, no wrong time unit and no parked core: the game's threads
want more than the four cores, and a thread that is woken waits behind one of its own priority (Horizon does not
let it take the core) until one blocks.
What was tried on that, each one run against 34.7 (`1903213b`, the pod, the renderer's fps):

| Change (a key, no code) | fps | What happened |
|---|---|---|
| `switch_wake_boost = 31` (new: a 0x3B thread is 0x3A while blocked, so it takes a core at once when woken, and 0x3B again before it runs on) | 32.2 | late after wake 2,776 to 313 ms a second, ready-no-core 1,509 to 3,491: the wait moved, and the polling threads poll twice as often (a Worker's sleeps 197 to 401 a second) |
| `switch_thread_priorities = "Main=0x3A"` | 32.4 | the main thread never waits (33 ms a second) and is not sliced: it runs 875 ms of each second, 26 ms a frame against 18.3, polling for the jobs the others now do later |
| `switch_requeue = 2` (the sampler's pause and resume alone) | 34.6 | nothing |
| `switch_thread_cores = "BinkAsy=0x8"` (`dd1ef87b`) | 31.6 against 34.4 | worse |

None is kept (the keys stay, off). With the cores full, the frame rate follows the CPU work a frame, on any thread.

### Three cuts that keep every result (`70386154`)

1. **The job worker's spin** (`tools/aw_worker_spin.py`, key `aw_worker_spin_yield`, on). The campaign's worker
   loop `sub_825E1AB0` starts its pass over the 37 queues again at once while the queue the shared hint names is
   closed to it: no kernel call, no spin hint; 42 % of Worker2's samples, a seventh of a core. A post-codegen step
   puts a yield (`svcSleepThread(0)`: to a thread queued on that core, else straight on) on the backward branch
   of a pass that found nothing. Timing only. Off against on, one run each on the same NRO: 35.5 against 37.4.
2. **`vpkd3d128` type 2 as NEON** (`tools/vpkd3d_neon.py`, 67 sites, 140 in the copies). The generator packs four
   floats to 2:10:10:10 lane by lane: eight scalar compares, four with a branch. In the skinning (`sub_825BB460`
   with `sub_825B9BD8` inside it, 12 packs a vertex) `fcmpe` alone was 931 of the function's samples, second
   after its loads (`hw/tools/hotpc10.sh` on `r9-final-2`). Now two vector compares, two selects, a mask, a shift
   by lane and an OR across lanes. Bit-exact: `tools/test_vpkd3d_neon.cpp` under qemu-aarch64, 8,008,192 vectors
   (the bounds and their neighbours, NaNs with payloads, denormals, both flush modes), 0 different. Not guard-run
   on the console. The rest of that function is already in the base's fast forms (fused multiply-add, estimates
   with Newton steps, one-instruction byte swaps); what is left is spills of its 64 live vector registers.
3. **The final composite without its loop** (`tools/aw_composite_glsl.py`). `ps_C27125024F8A4212` is the last
   full-screen pass at 1280x720: scene, two layers and depth (4 fetches), a blend by depth, a colour curve from a
   1D table (3 fetches), the tint. Its microcode has two jumps, so the translator wrote a state machine
   (`for (;;) switch`, every path's code repeated per case: 2,350 lines, 16 fetches in the text). Only two paths
   can run and they differ in one expression. Written straight with the original statements in the original order
   (786 lines, 7 fetches): the specialised DKSH 14,080 bytes to 2,816. **GPU: 4.36 to 1.03 ms a frame for that
   draw, 24.9 to 21.4 ms a frame in all** (`r9-shaders` against `r10-gpu`, 150 to 320 s, every other row the
   same). Pictures, the same view: `hw/r10/gpu/play_1903213b.jpg` (before), `play_70386154.jpg` (after),
   `side_by_side.jpg`: the same tone and colours (mean colour 100/87/92 against 97/83/89 with the camera a little
   elsewhere); no pixel comparison of one frame was possible. 74 more pixel shaders have such a loop; none is in
   the profile's first 22 rows. A `deko3d_glsl.bin` beside the NRO replaces the built-in package, so a shader
   change needs no build.

### The build, measured (`70386154`: the three cuts, LTO, its own console profile `r10-train`)

A = `1903213b` (the section above's tree with the wraps, the old profile), B = `70386154`, the order A B B' B'' B A
(B' with `aw_worker_spin_yield = false`, B'' with `switch_wait_stats = true`); the frame rate is the renderer's
(`hw/r10/final_abba.md`):

| | pod fps (slowest 10 s) | pod + fall fps | main / Server / Workers / render ms a frame | GPU ms | CPU % of 400 |
|---|---|---|---|---|---|
| A, two runs | 34.3 (32), 35.0 (32) | 32.7, 33.4 | 18.3 / 14.1 / 23.0 / 17.7 | 24.0 (24.8 with the fall) | 341 |
| B, two runs | 37.4 (36), 36.4 (33) | 35.2, 34.5 | 17.4 / 13.6 / 19.2 / 18.1 | 20.8 (21.6) | 337 |
| B', the worker's yield off | 35.5 (32) | 33.6 | 17.1 / 13.5 / 21.9 / 18.0 | 21.0 | 333 |
| B'', the wait statistics on | 36.8 (34) | 34.7 | 17.2 / 13.6 / 19.3 / 18.2 | 21.1 | 341 |

**36.9 against 34.65 in the pod (+6.5 %), 34.85 against 33.05 with the fall (+5.4 %); the GPU 24.0 to 20.8 ms.** The
worker's yield is about 4 % of it (one run), the pack and the shader the rest; the fall's slowest 10 s is 26 to 28
fps in every run of either build. For 60 the frame has 16.6 ms: the GPU is at 20.8 to 21.6, and the game's threads
with Renut's do about 68 ms of work a frame (main 17.4, Server 13.6, Workers 19.2, render 18.1) on four full cores.

**Next, in order:** (1) CPU work a frame, on any thread, since the cores are full: the render thread's vertex
conversion of streams "written lately" (about 39 % of its 18 ms), the Workers' and the Server's polls (a Worker
sleeps 195 times a second, the Server 36), the Bink threads (two, 6 ms a frame for the pod's glass); (2) the GPU's
16.6: the scene's fill at 1024x600 with 2x MSAA (`msaa_level = 1`: 2.9 ms, a picture change, the owner's call),
the two depth resolves (1.8 ms), the scene's blended `ps_CE2A43BE7C0FE99A` (2.6 ms, 187 draws); (3) a console
guard run of `70386154`'s copies (the pack's new form is in 140 places of them).

### Changelog of the builds on the console (continued)

| Line | File on the card | What it is |
|---|---|---|
| `... switch build 1903213b 2026-11-30` | `aw-rebase-ab/aw-rebase-ab.nro` (measured only) | `dd1ef87b`'s code with the wait statistics, the wake boost and the re-queue behind keys; the old profile |
| `... switch build 93e79d00-gen 2026-11-30` | the same file (played for the profile) | instrumented: not for playing |
| **`AW Rebase (test) switch build 70386154 2026-11-30`** (read from the run's log, `[build]` line; not off the screen) | **`sdmc:/switch/aw-rebase/aw-rebase.nro`** (SHA-256 `cda380fb9cf0ef1f…`, read back from the card; `aw-rebase-ab/` holds `1903213b`, the last run's) | the worker's yield, the 2:10:10:10 pack as NEON, the composite without its loop, the report's interval put right; LTO and its own profile. `switch_profile_stacks` taken out of the card's `katamari.toml` (it never helped); `banjo_system_core = 2` stays: 36.9 fps in Seoul's pod against 34.65, by the renderer's count. Its composite's variant is compiled on the console at first sight and kept in that folder's cache |

## The main thread's translated code: what the samples sit on, and three exact forms (30 November 2026, SwitchMain)

Read from SwitchRebase9's stack profile of `dd1ef87b` (`r9-final-2`, `hw/r10/final2_profile.log`, with that build's
ELF); nothing here was measured on the console by this section's author: the console's numbers are SwitchRebase11's.

**By instruction class** (`hw/main/classes.py`: each sampled pc's instruction, the function's copies of `x0` / `x1`
taken as the context and the guest base), main thread, 7,802 samples: loads from guest memory 40 % (21 % indexed
from the base, 19 % through a computed pointer), integer 17 %, float and vector 9 %, the host stack 11 % (loads
6.4, stores 4.6: half of it in the skinning), the context 8.4 % (loads 5.8, stores 2.6), byte swaps 0.7 %, table
lookups 1.8 %, register moves between the two units 1.3 %. The Server reads the same (guest loads 46 %). So the
game threads wait for memory above all, and the translation's own traffic (context and stack) is a fifth.

**By function**: the skinning (`sub_825BB460` with `sub_825B9928` / `9BD8` / `A7E8` / `AD60` inlined) 22 % of main,
19 % of the Server, 30 to 49 % of each Worker: 17.8 % of every sample of the run. Its loop for four vertices is
about 600 guest instructions and 1,166 host ones in a plain build (`hw/main/linecost.py`: instructions charged to
the copy's source lines): `vmaddfp` 2.9 each (the `fmla` and a move), `vnmsubfp` 2.7 (exact sign of zero), the three
card checks of its stores 102, the 2:10:10:10 pack 14.5 each, the unpack 10 each, `vrsqrtefp` 14 each. No single
form is left that halves it; a hand-written or GPU skinning is what would.

1. **A compare-and-swap that stores the value it compares with is a read** (`tools/guest_cas.py`, key
   `aw_guest_cas_same_reads`, on). The 360 compiler's InterlockedCompareExchange writes the loaded word back when
   its compare fails (`lwarx; cmpw; bne-; ...; stwcx. <the loaded register>`). The job scan `sub_825E15D0` (the
   main thread waiting for jobs; the Workers' `sub_825E1AB0` has the same four times) does it for every empty queue
   of its 37, on the hint word every game thread polls: an `ldxr` / `stxr` pair and a card store each time, **3.85 %
   of the main thread's samples at that one place** (`6d0280` and `6d026c`). `RexGuestCas` now reads the word when
   the new value equals the compared one (the same result, the same memory; `REX_GUEST_CAS_READS`), and
   `REX_GUEST_CAS_C` marks no card then. `tools/test_guest_cas.cpp`: 1,882,384 swaps against the plain one in all
   eight settings of the three bytes, 0 different, and four threads on one counter lose no increment (qemu-aarch64
   and x86-64). In the compiled copy the write-back is two flag loads and a load. **On the console the key shows
   nothing** (SwitchRebase11's `r11-a`, one NRO `96939d41`, which also has its yield in the main thread's assist
   loop and no profile of its own; pod, the renderer's fps and main / Server / Workers ms a frame): on 33.8 and 34.6
   (15.9 / 14.4 / 21.5 and 15.4 / 14.5 / 21.1), off 34.6 (15.8 / 14.1 / 21.1). With the yield the scan runs once a
   turn of the scheduler, so the pair's cost no longer adds up; the form stays (exact, and no write to the shared
   line).
2. **`vperm` as two one-register lookups** (`sdk/include/rex/ppc/intrinsics.h`; `REX_VPERM_TBL2`: the old form).
   GCC 15 builds `vqtbl2q`'s register pair in memory: in the skinning loops a store of each half and an `ldp`, one
   half a zero written as two 8-byte words. Now `TBL` of the first source and `TBX` of the second with the index
   XOR 16. `sdk/tests/vmx_helpers_neon_test.cpp`: 19,006,688 comparisons with the x86 form, 0 differences, on x86-64
   and under qemu-aarch64. 287 sites, 8 a loop of the skinning.
3. **`lvlx` + `lvrx` + `vor` as one unaligned load** (`tools/vec_lvlrx_load.py`, a post-codegen step before the
   copies; `REX_LVLRX_SPLIT`: the old form). 307 of the tree's 329 such triples whose two partial registers are dead
   after the `vor` (the control-flow walk of `tools/vec_dp_merge.py`); 22 stay. In `sub_825B9BD8`'s loop each is
   `cmn; b.hi; ldr; tbl` (the wrap test, the load, the reversal) against about 13 instructions with two block
   loads, two mask rows and a branch. `tools/test_vec_lvlrx.cpp`: 3,200,000 loads against the instructions'
   definition, 0 different; the forms self-check has `LvlrxOr` for the device. The guard cannot judge this one
   (the copy and its reference take the same form).

**Looked at and left**: the 10:10:10:2 unpack as NEON (six operations and four constant vectors against ten scalar
instructions: no fewer in loops that have no register left for the constants); the Workers' idle scan
(`sub_825E1AB0` at `22ca98`: generated code, the guest base reloaded from the stack and a context store every
queue: it has atomics, so the copy tool refuses it).



## Three agents' commits merged, measured with a stale profile; what the cores are spent on (30 November 2026, SwitchRebase11)

OLED in the hand; CPU 1020.0, GPU 460.8, memory 1331.2 MHz read back in every report; boot entry not confirmed:
provisional. The frame rate is the renderer's count. **The pod's window is now 13 to 103 s after the pod starts**
(`hw/tools/seq11.py`): the hatch opened 107 s in in two runs, inside the old 123 s window. Runs: `r11-*` under
`C:\Users\solim\SwitchLoop-work\runs\hw\campaign`; `hw/tools/tab11.py`, `rt11.py`, `lines11.py`.

**On `rebase` now** (after `08124ae8`): the job loops' yield in two more loops (`b294087e`, mine), SwitchMain's
compare-and-swap of the same value as a read, vperm as TBL+TBX, lvlx+lvrx+vor as one load (`96939d41`, `12d3fcd7`,
`a587233d`), SwitchRender's fused skinned-vertex conversion and its census (`f741663e`, `d0eb2739`), and three of
Bink's jump tables (`e387785c`, below). **None of it is in the NRO on the console**, which is still `70386154`.

| Build, keys | pod fps (slowest 10 s) | main / Server / Workers / render ms a frame | GPU ms |
|---|---|---|---|
| `70386154` (the console's), 4 runs | 37.1 (34), 37.1 (36), 37.2 (36), 35.7 (33) | 17.3 / 13.5 / 19.3 / 18.2 | 20.9 |
| the same, `banjo_renut_warm_helper = false`, 2 runs | 36.5, 36.3 | 17.6 / 13.6 / 19.4 / 18.3 | 21.0 |
| the same, `banjo_deko3d_command_stage_poll_us = 0` | 37.1 | 17.3 / 13.5 / 19.4 / 18.2 | 20.8 |
| `96939d41` (the CAS read and the two loops' yield), **old profile**, 2 runs | 33.8 (30), 34.6 (30) | 15.7 / 14.4 / 21.3 / 21.9 | 21.2 |
| the same, `aw_guest_cas_same_reads = false` | 34.6 (30) | 15.8 / 14.1 / 21.1 / 21.3 | 20.8 |
| the same, `aw_assist_spin_yield = false` | 32.9 (28) | 17.9 / 14.4 / 20.2 / 22.0 | 21.4 |

1. **A build with changed functions and the old profile is slower, and says nothing about the change.** `96939d41`
   is 3 fps under the build it is made from, and Renut's render thread, whose source is the same, costs 21.5 ms a
   frame against 18.2 at the same draws (its functions come out other sizes: `FastDrawLocked` 46,364 bytes against
   51,640). `docs/building.md` says it: a function changed since the instrumented build keeps no profile, and the
   whole-program inlining moves with it. So the per-commit figures of this section are not gains or losses of the
   commits; inside the one NRO the CAS key shows no difference, and the waiting loop's yield is +1 to +1.5 fps
   (the main thread 17.9 to 15.7 ms a frame, its "ready, no core" 309 to 428 ms a second). **Every candidate needs
   its own trained profile before its A B B A** (instrumented build, the loop's scenario once, `sw_pgo_merge.sh`,
   the use build: about 50 minutes). The instrumented build of `e387785c` was being built when this was written;
   the vperm, load and fused-conversion commits have no console figure yet.
2. **Where the four cores go in the pod** (`r11-prof`, `70386154`, the stack sampler; ms of each second at 35.6 fps):
   the skinning `sub_825BB460` alone is 623 (main 136, Server 95, the Workers 352, Backend 40): 17.5 ms a frame,
   the largest single block, and it runs on every game thread because a waiting thread does jobs. Renut's render
   thread 590, main 612, Server 474 (about 300 of it does not follow the frame rate), Workers 716, Backend 223, the
   two Bink threads 192, Database 110, sound and XMA 120, Renut's stage and warm helpers on core 3 96.
   **The system's own processes take 42 % of a core in the menus and 55 to 58 % in play** (400 less our threads
   less each core's idle time): more than the Server's fixed part. Which process was not found; a probe NRO
   (`hw/r11/sysload`, idle time per core and the process list with no game running) is written and was queued.
3. **The job scan** (`sub_825E15D0`, 6.0 % of main's samples): its hot spot is the exclusive load and store of the
   hint word for every empty queue, 37 a pass; SwitchMain's commit makes that a load. Workers 0 and 1 wait on the
   job event with a 1 ms timeout (125 to 190 wakes a second each): not CPU.
4. **TLB** (`banjo_tlb_test_s = 60`, `r11-a-6`): game memory is on 2 MB blocks and a miss costs nothing there
   (scattered against grouped: +0.6, -0.9, +0.5, -1.2, +5.0, 0.0 ns by view). **The NRO's own code and data do
   show a cost: text read +6.3, text run +4.5, read-only data +5.5, data and bss +6.3 ns**, although the log says
   the code blocks are in place ("text 49,260 KB and read-only data 150,732 KB ... on a copy in line with 2 MB
   blocks"). Not looked into.
5. **Three of Bink's jump tables were generated too small** (`tools/switch_check.py`: 11 cases each at
   `0x8271FF40`, `0x82722828`, `0x82723E94`; the switches had 8, 8 and 4, the rest trapped). That is the illegal
   instruction of SwitchRender's PC run (`exception C000001D` in `sub_82722770`, a Bink thread, at the switch's
   default): in the tree before its change, and it can stop the console's game the same way. Fixed in
   `app/overrides.toml`, generated again; `switch_check`: 0 truncated. Not yet run.

**Two corrections to the section above, from runs that ended after it was written.**

1. **It is the build's folders, not only the changed functions.** A control build of the very tree `70386154` was
   made from (`D:\recomp\SwitchRebase\wsltree-copies`, the same profile), built in SwitchRebase11's folders
   (`/root/nx/r11/ctl`, `/root/nx/r11/build/ctl`, `sw_build11.sh`), gave **33.5 fps in the pod against 37.1**, the
   render thread 21.8 ms a frame against 18.2 (`r11-ctl`; its NRO is 212,656,420 bytes against 211,120,420). So a
   profile trained in one pair of folders is not fully used from another (`-Wmissing-profile` on single objects
   reports the files found and "source locations ... have changed"; which part is lost was not found), and every
   `r11-a` row is that loss, not the commits. The next step is unchanged: train in the folders the use build is
   made in. The instrumented NRO of `e387785c` is built and waiting: `hw/builds/e387785c-gen/aw-rebase-ab.nro`
   (its build folder `/root/nx/r11/build/gen`, tree `/root/nx/r11/tree`; then the streams to `hw/pgo_streams`,
   `TREE=/root/nx/r11/tree sw_pgo_merge.sh`, and `sw_build11.sh use <commit> <date> -DBANJO_SWITCH_LTO=ON
   -DBANJO_PGO=use`). For a fair A the base needs the same treatment or the console's own `70386154` NRO.
2. **The system's background is small.** The probe NRO with no game running (`hw/r11/sysload/idle1.txt`): cores 0 to
   2 are 100.0 % idle and core 3 is 86 % idle, so the console's own processes use **14 % of one core** at rest. The
   42 to 58 % seen while the game runs is mostly work done for the game in other processes (the GPU driver, the
   display, audio, files), not something to switch off. The probe left its thread on core 3 when it ended and the
   Homebrew Menu after it did not answer sys-botbase until HOME was pressed: `main.c` must put the core mask back
   before it returns.

## A profile that is used, the merged work measured, overclock keys, a 40 cap (30 November 2026, SwitchRebase12)

**Why a profile was lost between folders.** Not the build folder (`-fprofile-prefix-path` covers it): the source
folder. GCC's id of a function without external linkage in the profile is a checksum over its source file's path as
the compiler was given it (`hw/r12/idt/t.sh`: two copies of one file, the public function's id the same, the static
and the anonymous-namespace ones' different; `-ffile-prefix-map` and `-fprofile-prefix-map` change nothing), and the
SDK's object names hold the path too (`rexruntime.dir/root/nx/r11/tree/sdk/...`). Renut's renderer and the SDK are
mostly such functions; the generated game code is public and kept its counts. So the control build read the game's
profile and dropped the renderer's (`FastDrawLocked` 0xb500 bytes against 0xc9b8; in this section's build 0xc8e0).
`app/CMakeLists.txt` now writes the source folder beside the profile at the instrumented configure and stops a use
configure from another one (`docs/building.md`). A second trap: **ninja does not see a new profile**, so a use build
in a folder that was built before recompiles only what the sources changed (136 of 1,112 steps the first time
here); the folder has to be emptied when the profile changes. A full use build is 9 minutes at `-j8`.

**The merged work, with its own profile** (`r12-train`, instrumented `e387785c`; tree `/root/nx/r11/tree`, folder
`/root/nx/r11/build/use`). `2bd08834` is `114a4862` plus this section's keys (off). OLED in the hand, CPU 1020.0, GPU
460.8, memory 1331.2 MHz read back in every report; A B B A, `r12-abba`:

| Build | pod fps (slowest 10 s) | fall fps | main / Server / Workers / render ms a frame (pod) | GPU ms |
|---|---|---|---|---|
| `70386154` | 36.9 (36), 36.2 (35) | 30.2, 28.8 | 17.3 / 13.5 / 19.4 / 18.4 | 20.9 |
| `2bd08834` | 38.5 (34), 39.1 (36) | 31.3, 31.7 | 15.0 / 13.3 / 20.2 / 14.7 | 21.2 |

+2.2 fps in the pod, +2.0 in the fall: the render thread 3.7 ms a frame less (the fused conversion), main 2.3 less
(the CAS read, the loops' yield, vperm, the unaligned load). Every core is still under 1 % idle.

**Picture options at stock** (`r12-pic`, `70386154`, pod): MSAA off (`msaa_level = 1`) 38.6 against 37.4 fps, the GPU
18.1 ms a frame against 20.8. **The internal resolution keys do nothing in AW**: the log's own count is "0 composites
scaled" (the composite's shader hash is N&B's), and the game draws its 3D at 1024x600 with 2 samples by itself, in
the hand and docked, then scales it to 1280x720 under the HUD; `banjo_renut_render_height_handheld = 600` ran 35.9
fps with the same targets. `asura_renut_scale_without_composite_list` with an empty `banjo_renut_smaa_after_ps`
is the untried way to scale them (HUD included). Shadow maps are the game's 1024x2048 and 512x2048; no key makes
them smaller (`renut_shadow_resolution` only multiplies). At stock the frame rate is the CPU's, so none of these is
worth its picture there.

**Skinning: not moved, not rewritten.** It already runs on every game thread (the job system: Workers 352 of its 623
ms a second, main 136, Server 95, Backend 40) and the four cores are 0.2 to 0.9 % idle, so there is no idle worker
time to move it into; only less work helps. The four kernels are quaternion skinning of quantised vertices (two
bones: shortest-arc blend, `vrsqrtefp` normalise, rotate position, normal and tangent, pack 2:10:10:10), about 600
guest instructions for four vertices; an exact hand-written form means writing 2,400 guest instructions' worth
again operation for operation, and a GPU form needs the vertex, weight and bone layouts decoded and the renderer's
streams fed from a compute pass. Neither was started.

**Overclock keys** `switch_overclock_cpu_mhz`, `switch_overclock_gpu_mhz` (0: stock, the default): the manual override
of the clock sysmodule on the card (`hoc:clk`, Horizon OC 0.41, API 1; `sdk/src/ui/switch_sysclk.cpp` SetManual). A
game closed from HOME leaves the override set, so a flag file beside the settings makes the next start without the
keys release it (seen: the run after the overclocked one read back 1020.0 / 460.8). The battery and charger are
read first and logged; under 30 % without a full-power charger the overclock is not asked for.

**A 40 cap that is 40.** With the display's grid a cap was rounded to whole refreshes, so 40 was 30. A cap that is
not a whole number of refreshes now keeps its own clock and each frame goes at the refresh nearest to it (held 2
and 1 refreshes in turn while the frame's work fits a refresh; a frame that ends after its refresh goes at once).
Simulated (`frame work 10 to 24.5 ms: 40.0 fps`); the game menu offers 30, 40, 60, Off.

**Left to run (the console went flat at 10:55, battery 1 % at 11:08, then off the network).** One overclocked run
exists: CPU 1785.0 / GPU 921.6 MHz read back, **53.1 fps in the pod** (slowest 10 s 52; main 10.9, Server 10.0,
Workers 13.4, render 13.0 ms a frame, GPU 16.5 ms; `r12-ocp-1`, five 10 s lines), and the stock run after it 38.4.
The console had been on a hub port of about 2.5 W for 90 minutes; it went off seconds after the next overclock
request. `e8994d22` (`hw/builds/e8994d22`, the same profile; `2bd08834` plus the battery check) is built and not yet
run. With the console on a real charger and above 30 %: `bash hw/tools/oc12.sh` runs, 260 s each, 1785/921,
1963/1075, both with MSAA off (the second with a 60 cap), a 40 cap at 1785/921, a 30 cap at stock, GPU 768 alone
(the docked clocks), CPU 1785 alone, the whole-frame scale at 600 lines, and the fused conversion's verify run, then
prints the frame-rate and pacing tables (`tools/tab11.py`, `tools/pace12.py`). Then promote: `python hw/nx.py put
hw/builds/e8994d22/aw-rebase-ab.nro sdmc:/switch/aw-rebase/aw-rebase.nro` and read its hash back. The card still
holds `70386154` in `sdmc:/switch/aw-rebase/` and `2bd08834` in `aw-rebase-ab/`.

**The runs, after the battery** (13:02 to 13:58, the console on a full-power charger, battery 46 to 87 %; `e8994d22`,
pod, 260 s each, `r12-oc-*`, `r12-bat`; clocks as read back):

| Clocks CPU / GPU MHz, keys | pod fps (slowest 10 s) | main / Server / Workers / render ms | GPU ms | 50th / 90th / 99th frame ms |
|---|---|---|---|---|
| 1020 / 460.8 (stock) | 39.5 (39) | 14.8 / 13.1 / 20.1 / 14.5 | 21.3 | |
| 1020 / 768 (the docked GPU clock, in the hand) | 41.4 (40) | 14.2 / 12.6 / 20.1 / 14.2 | 16.5 | 23.3 / 36.3 / 45.9 |
| 1785 / 921.6 | 53.4 (52) | 11.0 / 10.0 / 13.4 / 12.6 | 16.9 | 18.0 / 26.5 / 35.6 |
| 1963.5 / 1075.2 | 53.7 (51); fall 41.8 (one line) | 10.9 / 9.8 / 12.5 / 12.5 | 16.8 | 18.1 / 25.6 / 35.3 |
| 1785 / 921.6, MSAA off | 57.8 (55) | 10.3 / 9.2 / 12.5 / 11.6 | 13.7 | 16.6 / 24.6 / 32.9 |
| 1785 / 768, MSAA off (see the fault below) | 57.2 (55) | 10.5 / 9.2 / 12.5 / 11.7 | 14.8 | 16.8 / 25.2 / 33.6 |
| 1963.5 / 1075.2, MSAA off, 60 cap | 57.7 (55); fall 47.4 (one line) | 10.3 / 9.2 / 12.6 / 11.6 | 13.6 | 16.7 / 23.1 / 30.3 |
| 1785 / 921.6, MSAA off, whole frame at 603 lines | 54.6 (53) | 10.2 / 8.3 / 11.4 / 10.5 | 11.1 | 17.6 / 28.8 / 37.3 |
| 1785 / 921.6, MSAA off, 40 cap | 39.1 (37) | | 13.4 | 23.8 / 34.1 / 37.6 |
| stock, 30 cap | 29.0 (27) | | 21.8 | 33.4 / 38.5 / 51.6 |

1. **1785 / 921.6 with MSAA off is 55 to 58 fps in the pod**; 1963.5 / 1075.2 adds nothing over it there (53.7 against
   53.4 with MSAA on, 57.7 against 57.8 off), and the memory clock stayed at 1331.2 in every run. The whole-frame
   scale lowers the GPU's time (11.1 ms) and the frame rate with it (54.6): not the limit, and the HUD is scaled too.
2. **The caps hold their rate**: 40 gives 39.1 (the limiter 880 ms a second), 30 gives 29.0, 60 gives 57.7 with a
   shorter tail (99th 30.3 ms against 32.9). The stock 30 cap still has frames of 38 to 52 ms: the stock rate dips
   under 30 in places.
3. **A fault in the keys, not fixed**: a key left at 0 does not release that clock, so the run with only the CPU key
   after the run with GPU 768 kept GPU 768 (the row above). Both released only when both keys are 0.
4. **The fused conversion's verify run on the console** (`aw_renut_fused_convert_verify`, `r12-oc-10`): 550,046 streams
   of 1,109,708,112 vertices compared against the element loops, 0 different. Stock with the verify on was 33.3 fps.

On the console: `sdmc:/switch/aw-rebase/aw-rebase.nro` is `AW Rebase (test) switch build e8994d22 2026-11-30`,
SHA-256 `dacd43f555175f50…8e3c3b92`, read back from the card (the same as `hw/builds/e8994d22`).

## Performance mode as an option, and a clock key that releases on its own (30 November 2026, SwitchPerfMode)

The owner approved the 1785 / 921.6 MHz profile with MSAA off as an optional mode. Stock stays the default.

**Where it is.** The game menu's Settings tab (A+B+X+Y+L+R), the row **Performance mode** under Framerate cap,
Off by default; the key is `switch_performance_mode` (`app/src/cpu/banjo_enhancements.cpp`), written to the
player's file when the menu closes. The row's help has the warning (more heat and battery use) and the battery rule.
The row and its lines are English in every menu language (the table's fallback, as the vibration strengths).

**What it does** (`sdk/src/ui/switch_sysclk.cpp` `UpdateLocked`, `sdk/include/rex/ui/switch_sysclk.h`):

1. On: CPU 1785 and GPU 921 MHz are asked of the clock sysmodule (over the two overclock keys), at once, from the
   menu or at the start. MSAA is off only while the mode is given: `MsaaLevel()` (`banjo_renut_tuning.cpp`) answers 1
   then, and `msaa_level` is not written, so turning the mode off gives the player's MSAA back.
2. The battery is read first and again every 60 s while an overclock is wanted (the once-a-second thread). Under
   30 % without a full-power charger the mode is refused: what is held is released, MSAA is the player's, and a line
   is on screen for 15 s (`app/src/performance_notice.h`; 8 s for on and off). After a refusal 35 % or a full-power
   charger gives it back. With no clock sysmodule the mode is refused with its own line.
3. Off: back to the overclock keys, which are 0 by default (the console's own clocks).
4. **The fault of the keys is fixed**: each clock is on its own. A key at 0 releases that clock if this session
   holds it or the flag file (`clocks_override.flag`, now `<cpu> <gpu>` as held) says a session before left it set.
   A clean exit removes the flag.

Results stay exact: no game code path changes. The one renderer change is `MsaaLevel()`, which with the mode off
answers what it did (off the Switch the test is a constant false). No guard or qemu run was needed or made; the PC
build was not compiled.

**Seen on the console** (build `53345033`, handheld mode on a low-power charger (charger type 2), battery 100 to
92 %; not docked, so docked is not measured):

| What | Seen |
|---|---|
| The menu row (`hw/r13/160922-menu`, pictures `2-row`, `3-on`, `4-off`) | On: `asked ... CPU 1785`, `GPU 921`, `MSAA 1x from this frame`, the report's clocks 1785.0 / 921.6. Off: both released, `MSAA 4x from this frame`, 1020.0 / 460.8. On again and the menu closed: `switch_performance_mode = true` the one line added to the file |
| A start at stock after a session closed from HOME with the mode on (`r13-abba-1`) | `CPU released (left set by a session before this one)`, the same for the GPU; 1020.0 / 460.8 |
| Keys CPU 1785 + GPU 768, then CPU 1785 alone, then GPU 768 alone (`r13-keys-1..3`, 100 s each) | 1785.0 / 768.0; then `GPU released (left set ...)` and 1785.0 / 460.8; then `CPU released (left set ...)` and 1020.0 / 768.0 |
| The guard at the start, with a test's battery (`switch_overclock_test_battery = 20`: 20 % and no charger; `hw/r13/170717-guard-start`, picture `g01`) | `Performance mode: refused (the battery)`, the red-framed line on screen, 1020.0 / 460.8 in all 12 reports |
| The guard while running (`= -20`: from the 60 s reading; `hw/r13/170948-guard-later`) | on at the start (1785.0 / 921.6, 6 reports), then refused: both released, `MSAA 4x from this frame`, 1020.0 / 460.8 (6 reports) |

The guard was seen with the test key only: the console's own battery was never under 30 % in these runs.

**Measured** (the loop's Seoul scenario, 540 s, A B B A, `r13-abba-1..4`, clocks as read back):

| Run | pod fps (slowest 10 s) | fall fps (slowest) | main / Server / Workers / render ms (pod) | GPU ms pod, fall |
|---|---|---|---|---|
| stock, 1020.0 / 460.8, MSAA 4x | 38.6 (38) | 30.9 (29) | 14.9 / 13.1 / 20.2 / 14.7 | 21.1, 23.7 |
| Performance mode, 1785.0 / 921.6 | 56.9 (56) | 46.0 (40) | 10.5 / 9.3 / 12.6 / 11.8 | 13.6, 14.4 |
| Performance mode, 1785.0 / 921.6 | 56.2 (55) | 44.7 (40) | 10.6 / 9.3 / 12.6 / 11.9 | 14.0, 15.0 |
| stock, 1020.0 / 460.8, MSAA 4x | 39.3 (38) | 32.3 (31) | 14.7 / 13.2 / 20.2 / 14.7 | 20.8, 23.3 |

The pod is 56 to 57 fps with the mode against 39; the fall is 45 to 46 against 31 to 32, its slowest 10 s 40. The
battery went from 100 to 93 % over the four runs (about 40 minutes, two of them with the mode on) on the low-power
charger.

On the console: `sdmc:/switch/aw-rebase/aw-rebase.nro` is `AW Rebase (test) switch build 53345033 2026-11-30`,
SHA-256 `d04dc2fa77da00e8…0a22857f`, read back from the card (the same as `hw/builds/53345033`).

## Towards a locked 60 in Performance mode: where frames miss, three changes, the plan's levers (1 December 2026, SwitchLocked60)

Console in the hand, Performance mode on in every run (CPU 1785.0, GPU 921.6 MHz read back in every report, MSAA
off), the loop's Seoul scenario (540 s), runs `l60-*` under `C:\Users\solim\SwitchLoop-work\runs\hw\campaign`;
`hw/tools/route14.py` (segments, the frame-time bins, per-thread ms), `cache14.py` (the stream cache by 10 s line),
`rtprof14.sh` (one thread's samples by function). Segments: **pod** (13 to 103 s after the pod starts), **fall** (50 s
from the hatch), **after** (from there to the run's end: the player stands on the hotel floor while the level goes
on). **The first street fight was not reached**: the scenario's pad script does not walk, and the route was not
driven (`hw/tools/drive14.py` is written for it and was not run).

**How "under 16.7 ms" reads here.** The renderer's bins are the times between the game's Swaps. Uncapped, a run that
shows a new image at 59 of 60 refreshes still has only about half of those times at or under 16.75 ms (they scatter
around one refresh), so that share says little near 60. The table gives it as asked, and beside it the frames a second
of 60 (a new image at that share of the refreshes).

**Where frames miss** (`53345033`, the build that was on the console; `r13-abba-2/3`, `l60-census`, `l60-ab1-1/4`):

| Segment | fps (slowest 10 s) | Swaps <= 16.75 / 20 / 25 / 33.5 ms | main / Server / Workers / render ms a frame | "GPU" ms | CPU of 400 % |
|---|---|---|---|---|---|
| pod | 56.0 to 58.0 (55 to 57) | 45 to 49 / 63 to 68 / 82 to 87 / 99 % | 10.5 / 9.3 / 12.6 / 11.8 | 14.0 to 14.6 | 328 to 332 |
| fall | 44.1 to 46.0 (40 to 43) | 28 to 32 / 43 to 46 / 61 to 67 / 89 % | 12.0 / 11.3 / 16.7 / 17.1 to 18.6 | 14.4 to 15.0 | 333 to 342 |
| after | 51.8 to 55.1 (32 to 41) | 42 to 46 / 58 to 64 / 77 to 83 / 95 % | 11.2 / 9.6 / 13.6 / 12.8 to 13.8 | 10.0 to 10.5 | 333 to 339 |

1. **In this mode the frame is the render thread's.** The "GPU ms a frame" of the 10 s line follows the render
   thread's busy time (pod 12.8 and 14.8, fall 15.4 and 15.0, after 10.7 and 10.1) and did not follow the GPU clock in
   SwitchRebase12's runs (768 / 921.6 / 1075.2 MHz: 14.8 / 13.7 / 13.6): the GPU waits for commands. In a pod window
   at 58.7 fps the render thread's busy time is 12.8 ms on average and 20.6 ms at the 99th percentile.
2. **The fall's render thread was 17 to 21 ms a frame because of whole-buffer copies of the skinned vertices**
   (`aw_renut_diag_convert_census`, `l60-census`): the game writes its two skinned-vertex buffers in turn, a frame
   each, and every skinned model binds one from its own offset to the buffer's end. A split frame passes the
   "unwritten for three kicks" test inside one frame, so each such binding got a whole copy of up to 1.8 MB, which the
   next frame's skinning made stale: per 10 s 1,857 copies of 2.9 GB made, 2.2 GB hashed, 798 dropped for a write,
   the cache driven to its 384 MB limit and emptied by the pressure pass again and again.
3. **The stack profile of this mode was not obtained**: the run with `switch_profile_stacks` and `switch_wait_stats`
   ended a minute in with a memory access fault inside a copy of report text (`l60-prof`, `rex_crash.log`). Not
   looked into, not repeated with the stacks alone. The last render-thread profile is `r11-prof`'s (stock, before the
   fused conversion): vertex conversion 21 %, `FastDrawLocked` 15 %, `memcpy` 9 %, `PagesClean` 7 %.

**Change 1, kept: a vertex stream's whole-buffer copy waits for three unwritten frames**
(`aw_renut_whole_stable_frames = 3`, `13cc96f7`; `render/draw.cpp` `WholeRangeHeld`). The same picture: such a draw
converts its own range, as it does in the pod. A B B A, `l60-ab1`:

| Build | pod fps (slowest) | fall fps (slowest) | after fps (slowest) | render ms: pod / fall / after |
|---|---|---|---|---|
| `53345033` | 58.0 (57), 56.1 (55) | 44.1 (40), 44.3 (41) | 55.1 (41), 51.8 (32) | 11.7, 12.0 / 18.6, 17.7 / 12.8, 13.8 |
| `13cc96f7` | 56.0 (55), 57.5 (57) | **47.8 (46), 49.5 (47)** | 56.6 (48), 56.2 (49) | 12.1, 11.9 / 15.4, 15.2 / 10.7, 11.5 |

The fall's hashing went from 0.3 to 2.2 GB per 10 s to under 3 MB. The cache still reaches its limit there (static
buffers' whole copies, 100 to 560 MB made per 10 s): not looked into further.

**Change 2, kept: the skinning kernels as hand natives over four vertices a register** (`aw_skin_native`, `22d88190`;
`tools/aw_skin_soa.py` writes `app/src/cpu/hot/aw_skin_natives.h`). The four kernels inside `sub_825BB460`'s copy
(one to four bones a vertex) are compiled VMX: a vertex a register, a third of the instructions shuffles. The tool
follows the first vertex of each kernel's copy lane by lane and writes every lane operation once, each operand
holding that lane of four vertices: the same multiplies, fused multiply-adds, adds, estimates and bit operations with
the same operands in the same order, the shuffles gone: 62, 203, 232 and 261 lane operations for four vertices
(the two-bone loop: about 650 host instructions for four vertices against 1,105). A native declines a call (the copy
runs) unless the output is 16-byte aligned, the blend data even, nothing read overlaps what is written and the four
run-time permute tables hold what the tool assumed; `post_codegen.py` stops if the header is not what the copies'
statements give.

- **qemu-aarch64** (`tools/test_aw_skin.sh`, the Switch build's definitions; natives against the copies through
  `sub_825BB460`'s copy; vertices, stack frame and store cards compared): 9,750 calls, 1.19 M vertices, **0 calls
  different**: plain inputs byte for byte (362,238 vertices); with hostile floats 14,276 vertices differ in a NaN's
  sign and nothing else (two NaNs meeting in an add or a multiply give one of the two by operand order, which the
  compiler may swap: the rule the console guard has had since 30 November); with NaN payloads the same and the
  payload. x86-64: plain inputs 0 different; 5 of 6,000 hostile calls differ in a NaN beyond that rule, not looked
  into.
- **The guard on the console** (`22d88190g`: `-DSASRT_HOT_GUARD_FORMS=ON -DSASRT_HOT_IN_PLACE=OFF`,
  `banjo_hot_guard_calls=4000 banjo_hot_guard_period=64`, `l60-guard`): `sub_825BB460` 12,558 calls compared with
  the original's statements (registers and every stored byte), 0 not comparable, **0 differences**; over all copies
  11.08 M calls compared, 0 differences (1,880 registers differing in a NaN's sign).
- **On the console** the natives took every call: 61,000 to 78,000 kernel calls and 25 to 50 M vertices per 10 s,
  **0 declined**.

Same NRO, the key off and on, A B B A (`l60-ab2`):

| `aw_skin_native` | pod fps (slowest) | fall fps (slowest) | after fps | main / Server / Workers ms a frame (pod) | CPU of 400 % (pod) |
|---|---|---|---|---|---|
| false | 56.3 (55), 54.4 (53) | 48.2 (47), 46.8 (44) | 53.4, 54.1 | 10.8 / 9.7 / 13.6 and 11.0 / 9.8 / 13.4 | 337, 333 |
| true | **57.1 (55), 58.4 (57)** | 48.0 (46), 49.3 (48) | 52.8, 55.9 | 10.4 / 9.3 / **11.3** and 10.2 / 9.0 / **11.1** | 324, 326 |

The game threads do 3.2 ms less a frame (the workers 2.3) for +2.4 fps in the pod and +1.2 in the fall: the cores are no longer what limits the
pod (1 above). With the key off this build's workers are 1 ms slower than `13cc96f7`'s (12.6): the declined path's
copies are out of line and have no profile.

**Change 3, not measured: `frame_cap = Auto`** (`9a8d9d1b`; `app/src/katamari_keys.cpp`, the game menu's Framerate
cap row): the highest of 60, 40 and 30 the frames' own work fits (down a step when over a tenth of the last 60 frames
were late, up after 180 frames that would fit the faster step); 30 shows every image for two refreshes, 40 for two and
one in turn. **`aw_lod_bias`** (`0b5463d2`, off: 1) multiplies XModelGetLodForDist's first distance (aw-nx's
`MW2_LOD_BIAS`; its Switch build set 4 and measured 44.7 to 49.5 fps in the campaign's opening): changes the picture,
not measured here.

**The plan's levers** (`D:\recomp\SwitchPlan\plan.md` 5a):

| Lever | State on `rebase` |
|---|---|
| C1 fewer draws by the game's own detail settings | The console build has no working detail dvars (aw-nx's `model_detail.cpp`); the one lever is the LOD distance: `aw_lod_bias`, in, off, not measured here |
| C2 the render thread's cost a draw | The base's set is on (the 10 s lines); 11 to 12 ms a frame at about 1,050 draws in this mode: the limit now. Change 1 above. No profile of this mode |
| C3 LTO and PGO from the console | In (`r12-train`, SwitchRebase12: +2.2 fps at stock). The functions changed since keep no profile; not trained again |
| C4 the generator's forms | In (the base's defaults; SwitchMain's three forms) |
| C5 native hot functions | 1,245 guard-verified machine copies (SwitchRebase9); the skinning natives above |
| C6 stereo mix, XMA frame cache | `audio_stereo_direct` on; **`banjo_xma_frame_cache = false`** in `app/katamari_switch_defaults.toml` (Katamari's line): not tried for this game. The loop's runs are muted |
| C7 the fourth core | In: `banjo_system_core = 2` (+7 %, SwitchRebase8/9) |
| C8 2 MB blocks | Guest memory: in, a miss costs nothing (`r11-a-6`). The NRO's own text and data showed +4.5 to +6.3 ns: not looked into |
| C9 the log | `log_level = "off"` in the player's defaults; the loop's runs log at info (their 10 s report on the game thread). `log_async` not tried. `docs/render-thread-turn-offs.md`'s three keys qualify by its rule (0 inert draws skipped, no stream made cacheable again, in five runs): not set, not measured |
| G1 clocks | Stock is 460.8 in the hand; this mode 921.6 |
| G2 resolution | The game draws its 3D at 1024x600 itself; the keys do nothing; the whole-frame scale lost 3 fps (SwitchRebase12) |
| G3 shadows, G4 post | 1.35 ms of 22 at stock; no key makes the maps smaller. Post: the game's own composite, 4 ms at stock |
| G6 per-draw GPU profile | Done at stock (SwitchRebase9); not in this mode |
| G7 ZCULL, early depth, compression | On (`banjo_deko3d_zcull`, `_early_z`, `_depth_compression`) |

On the console: `sdmc:/switch/aw-rebase/aw-rebase.nro` is `AW Rebase (test) switch build 22d88190 2026-12-01`,
SHA-256 `3725239403e3dedb…493c3a4b16`, read back from the card (the same as `hw/builds/22d88190`). The player's
settings file there was not touched.

## Performance mode: the render thread does not set the frame; eight keys measured, none kept (1 December 2026, SwitchLocked60b)

Console in the hand, Performance mode (CPU 1785.0, GPU 921.6 MHz read back in every report), the loop's Seoul
scenario (540 s), runs `b-prof`, `b-ab1-*`, `b-ab2-*` under `C:\Users\solim\SwitchLoop-work\runs\hw\campaign`,
`hw/tools/route14.py`. Segments as in the section above: pod, fall, after (the player on the hotel floor). **The
street fight was not reached again**: while `input_script` is set the title reads nothing else (sys-botbase's pad is
ignored, `r14/drive-235938-street1`), so a route cannot be driven by hand; `input_script_hand_over = N` (new, `ef23046c`)
gives the real pad back after N seconds and was not used yet.

**The stack profile** ran with `switch_profile_stacks` alone (`b-prof`; the crash of `l60-prof` was with
`switch_wait_stats` beside it: a write fault in the log writer's `fwrite`, not looked into further). Render thread,
share of its samples, pod / fall / after: `ConvertVerticesBody` 28.7 / 18.3 / 9.9, `FastDrawLocked` 11.1 / 13.0 /
14.4, `PagesClean` 7.6 / 10.7 / 10.5, `WholeGeometryTry` 7.1 / 5.8 / 4.5, `Replay` 3.8 / 6.4 / 8.0, `memcpy` 3.5 /
4.7 / 5.5. The conversion is the skinned models' 24-byte vertices, written by the game every frame: 3.2 to 3.7 GB of
host vertices in 10 s of the pod. Main and Server: the skinning natives 21 % and 16 % of their samples, the rest flat
(no row for guest-memory reads).

**The render thread is not what limits the frame.** `aw_renut_parallel_fills_kb = 192` (new) shares a kick's
conversions with the two untile helpers: the render thread went from 12.2 to 10.7 ms a frame in the pod and 15.2 to
13.9 in the fall, two thirds of the pieces converted by a helper, and the frame rate did not move. The process uses
323 to 350 % of 400 in every segment: as at stock (SwitchRebase10), the frame follows the CPU work a frame on all
threads together, not one thread. The line "the render thread now sets the frame" of the section above is wrong.

Keys on one NRO against the same NRO without them (`761e0f68`, `df82d6ee`; fps pod / fall / after):

| Key | Runs | fps | Kept |
|---|---|---|---|
| none | 5 | 58.1, 58.5 / 50.1, 49.8 / 55.8, 55.4 (and 58.5 / 50.0 / 55.1 with the vertex state dedupe below) | |
| `aw_deko3d_stage_drain_wake` (a drain wakes the napping command stage) | 1 | 57.2 / 48.5 / 53.0; the drains' wait 704 against 696 ms in 10 s | no |
| `aw_renut_parallel_fills_kb = 192` | 1 (the second ran at stock clocks) | 57.7 / 49.6 / 54.1 | no |
| `banjo_renut_stream_cache_mb = 256` | 2 | 57.0, 58.6 / 48.7, 50.0 / 54.9, 55.5 | no |
| `asura_deko3d_vtx_state_dedupe` | 1 | 58.5 / 50.0 / 55.1 | no |
| the same with `aw_renut_wide_first` (a position-only stream draws from the wide copy) | 1 | 56.4 / 47.3 / 53.2; the upload ring 4.3 to 4.9 GB in 10 s against 3.4 to 4.0: the wide copy it queues is mostly not the one the lit pass asks for | no |
| `banjo_xma_frame_cache = true` (C6) | 1 | 56.8 / 48.6 / 54.2 | no |
| `sasrt_gpu_skip_inert_draws`, `banjo_renut_stream_redeem`, `switch_perf_count_calls` = false (C9) | 1 | 58.4 / 50.0 / 55.7 | no (nothing) |
| `aw_lod_bias = 4` (C1, changes the picture) | 1 | **59.4 / 51.2 / 57.3**, CPU 315 % of 400 in the pod against 327 | a preset for the owner: +0.9 / +1.4 / +1.9 |
| `frame_cap = Auto` | 1 | 47.5 / 42.9 / -: 118 changes of step in 540 s, 60 and 40 in turn every 5 s | no: fixed in `9acf87e6` (a step up that does not hold doubles the wait for the next), not measured |

All new keys are off. `aw_renut_form_share` (`9586b0e3`: one conversion for every declaration of the same stream
form) is built and not measured. Proof for the conversion keys: `tools/test_vertex_convert.cpp` under qemu-aarch64,
696,384 streams converted in pieces and 64,416 narrow against wide, 0 different.

**C8.** The NRO's own code is already on 2 MB blocks: `[code blocks] text 48848 KB and read-only data 150736 KB and
data now on a copy in line with 2 MB blocks` in every run's log (`banjo_code_blocks`, `ssasr_code_blocks_data`).

**C3 was not done.** The instrumented NRO is built (`hw/builds/9acf87e6-gen`, folder `/root/nx/r11/build/gen`); the
training run was not made.

**Why the runs stopped (02:10).** The console sat on a low-power charger and fell to 29 %: `[clocks] battery 29 %,
charger 2 ... overclock not asked for`, so Performance mode was refused from the end of `b-ab2-7` on (`b-ab2-8` ran at
1020.0 / 460.8 and is not in the table). It needs the full-power charger and 35 %.

**Distance to a locked 60 in Performance mode.** Pod 58 fps, fall 50, after 55 to 56 at 323 to 350 % of 400 CPU. A
frame's CPU work has to drop by about a tenth in the pod and a quarter in the fall. Skinning and the conversion of
its output are the largest single block (a fifth of main and Server, 2 to 3.5 ms of the render thread); every exact
key tried moved nothing, and the LOD preset gave 1 to 2 fps. Skinning on the GPU is the lever left that is large
enough, and it is not started.

On the console: `sdmc:/switch/aw-rebase/aw-rebase.nro` is still `22d88190` (not touched). The test folder's NRO
(`aw-rebase-ab/`) is a broken upload (the push of `9586b0e3` was stopped part-way): the next run must push again.

## Where the four cores go inside a frame: a core trace, the references' thread techniques, packed normals (1 December 2026, SwitchCores)

Console in the hand at **stock clocks** in every run (CPU 1020.0, GPU 460.8 MHz read back): the battery was at 23 to 28 %
on a low-power charger all night, so Performance mode was refused and none of this section is measured in it. The loop's
Seoul scenario, runs `c-trace`, `c-trace2`, `c-pk-*` under `C:\Users\solim\SwitchLoop-work\runs\hw\campaign`;
`hw/tools/run16.py` (the loop's runner, also fetching the trace files), `hw/tools/coretrace16.py`, `hw/r16/`.

**`switch_core_trace`** (new, off; `sdk/src/ui/switch_perf.cpp`, `CoreTrace`): at the seconds it lists, a burst of
`switch_core_trace_ms` (2,500) is written to `logs/rex/rex_coretrace_<n>.txt`. A sampler pinned to each core at 0x29
wakes every `switch_core_trace_us` (1,000): its wake-up switches out whoever ran there, and `svcGetLastThreadInfo`
names that thread by its thread-local region (a thread of another process and the idle thread are refused with their
own result codes), with the core's idle time from the kernel. The waits' wraps (`switch_wait_stats`, turned on by the
key) note every blocking kernel call of every thread with its address, and every signal of an address with its
thread, so a wait is matched to who ended it. Frame marks: the render thread's present and the game's Swap.
`InfoType_ThreadTickCount` with a core number reads 0 for every thread on this firmware, so "who ran on a core" is
1,000 point samples a second a core, not times. Ten bursts a run: 3 in the pod, 3 in the fall, 4 after it.

**What the trace shows** (`c-trace2`, `hw/r16/trace2_all.txt`; bursts 1 to 9, 23 to 31 ms frames):

| Core | Idle | Who ran there (share of the samples) |
|---|---|---|
| 0 | 0.2 to 0.7 % | the game's threads 100 %: Main 16 to 23, Server 18 to 23, Worker0/1 9 to 16 each, Backend 5 to 9, Worker2 4 to 8, Database, Bink |
| 1 | 0.2 to 0.4 % | Renut's render thread 59 to 72 %; the game's threads the rest (Main 6 to 9, Server 3 to 9) |
| 2 | 0.1 to 0.7 % | the game's threads 96 %; Renut's 0x2D thread 4 % |
| 3 | 0.7 to 1.0 % | **other processes 49 to 53 %**; the command stage 5 to 8 %, the warm helper 3 %; the game's threads about 35 % |

(Burst 3 has 2.2 to 3.0 % idle on every core; burst 4 is a 560 ms load frame and burst 10 the end of the scenario.)

1. **There is no idle core and no idle gap: 0.3 to 0.7 ms of a frame's 100 to 125 core-milliseconds.** Each game thread
   spends 31 to 46 % of its samples on core 0, 10 to 19 % on core 1, 27 to 49 % on core 2 and 4 to 12 % on core 3: the
   kernel spreads them as evenly as the two cores they do not own allow. Nothing is pinned to a core beside another
   thread that needs it.
2. **The game's threads have about 2.65 cores** (cores 0 and 2, a third of core 1 and of core 3) **and ask for about
   five.** A frame, in ms (running / blocked / ready with no core): Main 12.3 to 15.8 / 0.7 to 1.4 / 9.7 to 14.9,
   Server 12.6 to 14.8 / 2.5 to 4.0 / 8.7 to 10.7, Backend 5.4 to 6.8 / 4.5 to 5.2 / 14.1 to 20.1, Worker2 2.9 to 4.7
   / 9.7 to 11.3 / 10.9 to 13.7, Workers 0 and 1 6.3 to 9.7 / 9 to 13 / 5.3 to 8.8. The main thread is never blocked
   and runs half the time; in the last 4 ms before a Swap the game's thread is running 46 to 57 % and waiting for a
   core 37 to 50 %. So the critical path is every game thread at once: frame time = their work / 2.65.
3. **Who waits for whom.** Server, the Workers and Backend block on events the main thread sets (1.4 to 6.0 ms a frame
   each) and are 2.4 to 11.7 ms a frame late after the wake (they queue behind a thread of their own priority; the
   Workers' 1 ms timed sleeps are 0.7 to 3.5 ms late). The render thread never waits for a core (0.1 ms); it runs
   13.7 to 22.3 ms a frame and blocks 2.2 to 3.7 ms on the command stage (4.5 to 7.5 drains), 2.3 to 3.4 ms with no
   work, 0.1 to 1.5 ms on the GPU. At stock it is busy or blocked on its own stage for nearly the whole frame in the
   fall and after it; in the pod at stock the GPU (22.3 ms of a 24 ms frame) is as tight.
4. **Polling.** All yields are `svcSleepThread(-1)` (libnx's `sched_yield`: with core migration), so a yield already
   takes a waiting thread from another core. With the cores full a yield gives the core away for 0.2 to 1.4 ms
   (median): nothing spins. Only where the GPU sets the frame (the pod at stock, `c-trace` burst 2) do yields return
   at once: Worker2 4.4, Main 2.7, Backend 2.4 ms a frame in such runs, on cores nobody else wanted. The command stage
   and the warm helper sleep 59 to 86 and 100 to 149 times a frame on core 3 (the 200 us poll): 8 to 11 % of that core.
5. **Other processes take half of core 3 while the game runs** (14 % at rest, SwitchRebase11's probe): 12 to 14
   core-ms a frame, as much as the main thread. Which process was not found (the GPU driver's submits, 6 kicks a
   frame, the display and audio are the candidates). It is the largest block nobody has looked into.

**So no placement or priority change follows from the measurement,** and none was made: the earlier ones
(`switch_thread_priorities = "Main=0x3A"`, `switch_wake_boost`, single threads on core 3, SwitchRebase10) lost
2 fps each for the reason in 2. `banjo_deko3d_command_stage_float` (the stage on cores 1 to 3, for 3's drains) was
queued for an A B A B and not run: the console went to another agent at 04:02 with 23 % of battery.

**`aw_renut_packed_normals`** (new, off; `render/vertex_format.cpp`, plume `R10G10B10A2_SNORM`): a normalized
2:10:10:10 vertex element stays a packed word the GPU decodes (deko3d `10_10_10_2` Snorm / Unorm) instead of four
floats from tables; a w the declaration fixes at 1 is written into the word's top bits. The skinned 24-byte vertex
of the lit passes becomes 24 host bytes in one masked byte-swap pass instead of 48. qemu-aarch64,
`tools/test_vertex_convert.cpp`: 31,360 packed streams, 10,387,904 packed elements decoded by the normalized rule
(v / 511 not under -1, v / 1023) against the floats of the key-off conversion, 0 different; whether the Tegra's
decode is that rule to the last bit was not checked on the console (the base trusts it for the 16-bit formats).
One NRO (`76c7436a`), the key on and off, one run each, with the two trace runs beside them (fps pod / fall / after;
render thread ms):

| Run | fps | render ms | upload ring per 10 s (pod) |
|---|---|---|---|
| `c-trace` (`20584167`, trace on) | 41.3 / 34.7 / 40.7 | 15.1 / 19.7 / 15.5 | |
| `c-trace2` (`ac5a9a9c`, trace on) | 40.6 / 34.5 / 38.0 | 15.7 / 20.1 / 16.6 | 2.4 to 2.9 GB |
| `c-pk-2`, key off | 41.5 / 35.2 / 41.9 | 15.2 / 20.5 / 15.3 | |
| `c-pk-1`, key on | 41.9 / 34.4 / 39.2 | 14.9 / 20.1 / 16.1 | 1.65 to 2.0 GB |

A third less vertex data uploaded and no frame gained at stock (the "after" segment is free play: 38.0 to 41.9 between
equal runs). The stills of the two runs show nothing wrong (characters go dark in both by the moment); no frame was
compared. **Not kept: off.** It has to be measured again in Performance mode, where the pod is not the GPU's.

**Skinning on the GPU, scoped from the Performance-mode stack profile** (`b-prof`, `22d88190`; `hw/r16/skin.sh`): the
skinning kernels are 21 / 18 / 31 / 32 / 83 / 11 % of Main / Server / Worker0 / Worker1 / Worker2 / Backend in the pod
(16 / 12 / 20 / 18 / 82 / 8 % in the fall) and the conversion of their output 28 % (23 %) of the render thread. With
each thread's ms a frame that is **9.3 + 3.5 = 12.8 ms of the pod's 56 ms of CPU work a frame (23 %) and 8.6 + 3.6 =
12.2 of the fall's 70 (17 %)** [INFERENCE: sample shares times CPU time]. The pod needs 10 % less and the fall 25 %, so
it would lock the pod and bring the fall to about 57 to 59 fps, less whatever the bone matrices' upload and the
dispatch cost. No prototype was built: the stock-clock console cannot show a CPU gain in the pod (3 above), and the
work is bo2's (the skinning jobs as compute dispatches, the draws' streams bound to the GPU buffer, every reader of
the skinned vertices found first).

### The references' CPU, thread and scheduling techniques against aw-nx (`D:\recomp\SwitchPlan\refs`)

**in**: already in aw-nx (where); **measured**: tried on the console, with the result; **n/a**: why.
`renut-base.git` and `renut-files.txt` are the base's own tree and file list: its rows are `docs-only`'s.

| Reference | Technique | Status |
|---|---|---|
| bo2-technical.md | The fourth core from a four-core forwarder, threads placed by rule (+11.9 to +16 %) | in: `banjo_system_core = 2` (`app/katamari_switch_defaults.toml:217`, `sdk/src/core/threading_switch.cpp:54`; +7 %, SwitchRebase8) |
| | Mixer and XMA decoder alone on core 3 | in part: the Audio Worker on core 3 at 0x2B (`sdk/src/system/xthread.cpp:543`); the XMA Decoder floats (`banjo_system_core_xma = false`: core 3 is half the system's) |
| | Core-3 failsafe | n/a: the game's threads float over all four cores, nothing of the frame is pinned behind the system |
| | Job-system polls sleep or yield instead of spinning; blocked jobs sleep (+1.2 %) | in: `aw_worker_spin_yield`, `aw_assist_spin_yield` (`app/src/cpu/banjo_enhancements.cpp:316`), `switch_yield_backoff` (`sdk/src/core/threading_posix.cpp:170`); measured here (4 above) |
| | Kernel objects on the address arbiter | in: `thread_event_address_wait` (`threading_posix.cpp:101`) |
| | The log on its own thread (+1.0 %) | in: `log_file_writer` (`sdk/src/core/logging.cpp:162`); the player's default is `log_level = "off"` |
| | Thread priorities: -2 to -5.4 % | measured, the same (SwitchRebase10: 32.4 and 32.2 against 34.7) |
| | Skinning on the GPU, its job store sharded | not in: scoped above |
| | XMA frame cache (+3.8 %); LTO and PGO | measured, no gain (SwitchLocked60b); in |
| HowToDeko3d.md, deko3d-devlog.md | The compile worker: one thread at 0x3B that sleeps on a condition variable | in: the compile threads on core 2 (`sasrt_compile_threads_core`, `banjo_renut_tuning.cpp:93`) |
| | No busy helper threads (a spinning copy helper starved the sound) | in, with the 200 us polls of 4 above |
| | "Know which limit you are working on" | measured: 2 and 3 above |
| SwitchWakerHD (cpu-threading-plan.md, switch-port.md, performance.md) | A core layout: the main thread alone on a core, the render thread on another | measured: the pinned layouts lost or were overtaken by mode 2 (SwitchRebase8/10); six threads share the jobs here |
| | Host service threads at 0x2C, audio above the render thread | in: render 0x2C on core 1, stage 0x2E, helper 0x2F, audio 0x2A / 0x2B |
| | The render thread pinned to one core (+0.4 to +0.5 fps there) | in |
| | Queue locks spin 256 yields before they sleep | n/a: the SDK's waits are on the arbiter; `thread_event_spin` is the base's key (blur-nx: noise) |
| | A copy thread on core 3 that spins 300 us before it sleeps | in as the base's command stage and its poll |
| | A console sampler; A B B A routes; a core-3 probe | in (`switch_profile_stacks`, the loop, `hw/r11/sysload`) |
| | Game loops forked over free cores (stopped at the proof) | n/a: the engine has its job system and no core is free |
| nfsmw-nx (platform-notes.md, measuring.md, audio-and-video.md) | Only 0x3B is time-sliced; lower the hog, never raise the starved | in as the layout; measured (`switch_wake_boost`: worse) |
| | A preferred core does not pin; an exclusive mask does, and made the worst frames worse | measured: the table above |
| | The Direct3D layer's busy waits as real waits | in: Renut's hooks (`BlockOnFence_hook`, the Swap's frames-ahead wait) |
| | The audio server raised; thread names matched by prefix | in (`RexSwitchApplyNamedPriority`) |
| torchlight-nx (CLAUDE.md, RENDU_NATIF.md, DECOUVERTES) | 2 MB blocks for the guest window and the NRO (15 to 17 %) | in: `banjo_code_blocks`, `ssasr_code_blocks_data` (`sdk/src/core/memory_switch.cpp:341`); the TLB test shows no cost left (SwitchRebase11) |
| | A core reserved for the main thread (2 to 3 % there, longer worst frames) | n/a: as the pinned layouts |
| | The fence wait as a sleep; `appletSetCpuBoostMode` only in loads | in; n/a in play (it drops the GPU to 76.8 MHz) |
| | The compile thread at 0x3C | n/a: refused for an application here (HowToDeko3d) |
| mkdd-nx | Audio above the renderer; helpers sleep on a condition variable | in |
| docs-only (the base, sa2-nx, katamari-nx) | `banjo_renut_core_layout` | measured as the pinned layouts; off |
| | The command stage on the system core; `_float`; `_poll_us` | in; `_float` queued, not run; `_poll_us = 0` measured (SwitchRebase11: nothing) |
| | `switch_thread_priorities` / `_cores`, asura-nx's layout keys | in as keys; measured worse |
| | `thread_event_spin`, `switch_yield_spin`, `banjo_renut_ring_spin_us` | off: a spin takes a core another thread waits for (2 above) |
| | Handle lookups off the global lock; the XMA kick without its lock | in (`sdk/src/system/util/object_table.cpp:30`); the kick's key is off, not measured |
| | Untile helpers on cores 0 and 2 | in (`render/textures.cpp:157`) |
| | Movie decode raised to 0x2C | n/a: Bink is the game's own code |

On the console: `sdmc:/switch/aw-rebase/aw-rebase.nro` is still `22d88190` (not touched); the test folder
(`aw-rebase-ab/`) holds `76c7436a`.

## Skinning on the GPU: a compute pass, checked on the PC; not yet run on the console (1 December 2026, SwitchSkinning)

**State.** `aw_gpu_skin` (new, **off**) is built for the PC and the Switch (`3a4de741`) and checked on the PC. The
console was not used: its battery was at 6 % by then. So there is no console frame rate, no CPU ms saved and no
console picture yet, and the key stays off until there is.

**What it does.** The game skins every model surface on its job threads: `sub_825BB460` calls up to four kernels (one
to four bones a vertex), each writing 24-byte vertices into one of two vertex buffers filled in turn, which the
render thread then converts to host floats. With the key:

- **A kernel call is kept, not run** (`app/src/cpu/aw_gpu_skin.cpp`, `Take`, called from the natives' wrapper that
  `tools/aw_skin_soa.py` writes): the bones are copied (they are on the caller's stack; a copy equal to the thread's
  last one is shared), the model's vertex and blend addresses and the scale are noted, and the call is found again by
  the physical address its vertices would have had. A call the natives would decline (output off a 16-byte line,
  other table bytes) stays the CPU's.
- **One compute pass a vertex layout a frame** (`render/draw.cpp`, `awskin::MakeBatch`; `shaders/host/aw_skin_cs.hlsl`):
  the first draw that binds such vertices in a layout (the depth and shadow passes' position alone, the lit passes'
  position and two normals) has every fresh call of that buffer written straight into host vertices, a thread a
  vertex. The host vertices mirror the guest buffer, so a draw's stream is found from its address alone.
- **The kernels in the shader are the game's own statements** (`aw_skin_kernels.hlsli`, written by
  `tools/aw_skin_soa.py` from the same graph as the natives; `--check` covers it): each value is kept as its 32 bits,
  and the packed normals are decoded from the CPU conversion's own tables.
- **Whose calls a draw's are**: a call carries the count of game frames swapped; a draw takes calls of its own count
  or one less (the scene two frames before wrote the same buffer), and of its own buffer (the fetch constant's end
  names it).

**Two things found in the game's kernels** (the test's first runs):

1. A kernel whose output is 8 bytes off a 16-byte line (an odd number of vertices before it) stores every pair from
   the line's start: 8 bytes early, over the two packed words of the vertex before.
2. The two-bone kernel leaves the last vertex of a count of 4n + 3 unwritten.

Such calls are left to the CPU or their count cut the same way; neither came up in Seoul (0 calls left to the CPU).

**Checks.**

| Check | Result |
|---|---|
| `tools/test_aw_skin.sh 3000` (the shader's kernels as C++ against the natives; qemu-aarch64 with the Switch build's definitions, and x86-64) | 732,145 vertices, 0 calls different on both; the natives against the copies as before (0 different on aarch64) |
| PC, D3D12, Seoul to the hotel floor, `aw_gpu_skin_verify` (the CPU skins too; the GPU's vertices read back), `out/pc_runs/skin2` | 4.23 billion vertex comparisons: **0 positions and 0 packed components over the tolerance** (1e-4 of the value; one step of 10 bits), 76,852 vertices (0.002 %) with a packed component one step off, 211,580 with a NaN position not compared; 0 draws dropped, 0 calls left to the CPU |
| PC, the key alone (`skin_ab_true`, 380 s) | no draw dropped, no error; stills `captura_015` to `017` |

The first verify run had 37 % of the vertices one step off: the PC's CPU kernels round a multiply-add's product first,
and the unpacking of a normal (3.0 + field / 2^22, times 8200, minus 24624) keeps its digits only when fused. The
shader now rounds as the build's CPU does (fused on the Switch, where the CPU's is `vfmaq`; split on the PC). On the
console the GPU's own multiply-add and reciprocal square root remain: **not measured there**.

**Not done, and what is not known.**

- No console run: no frame rate, no CPU ms, no picture, no gate result. The PC's two runs (key off and on) reach
  different moments at the same second and say nothing about the cost.
- Every skinned draw leaves the fast draw path for the full one (172 a frame in the pod on the PC); what that costs
  the render thread on the console is not measured.
- A draw whose stream has another form than those two is dropped, and a stream that starts inside a call's vertices
  reads what the CPU did not write; both are counted in the 10 s line and were 0 in Seoul.
- Whether the game's CPU reads its skinned vertices anywhere was not searched; nothing in Seoul's opening showed it.

**`switch_core3_probe`** (new, off; `sdk/src/ui/switch_perf.cpp`): the kernel names no other process's thread
(`svcGetLastThreadInfo` answers "unknown thread") and gives no other process's CPU time, so the half of core 3 the
core trace found cannot be read by process from inside the game. The probe measures it by priority instead: a thread
pinned to core 3 spins 120 ms at each priority from 0x3B to 0x1C, and what it did not get went to threads above that
priority; it also lists the running program ids. **Not run yet.** With no game running (`hw/r11/sysload/idle1.txt`,
30 November) core 3 was 14 % busy and these programs beside the system's own were running: SaltyNX
(`0000000000534C56`), sys-clk or Horizon OC's clock module (`00FF0000636C6BFF`), MissionControl
(`010000000000BD00`), nx-ovlloader (`420000000007E51A`), sys-ftpd-light (`420000000000000E`), SysDVR
(`00FF0000A53BB665`), sys-botbase (`430000000000000B`) and `0100000000000421`, not identified [the names from the
ids as commonly published, not read from the console].

On the console: nothing changed (`aw-rebase.nro` is `22d88190`; `aw-rebase-ab/` holds `76c7436a`). The NRO of
`3a4de741` is in `hw/builds/3a4de741`.
