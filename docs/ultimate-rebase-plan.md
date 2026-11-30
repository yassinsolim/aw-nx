# aw-nx on the ultimate base: the inventory

Written 2026-11-29, step R1 of the rebase plan (`D:\recomp\SwitchPlan\plan.md`, the owner's decision of the same
day). This branch (`rebase`) starts as the whole tree of
[renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) at `b724b9f6`
([ultimate-sync.md](ultimate-sync.md)); the original project is aw-nx v0.3.0 (`120f05c`, branch `main`, which is
never changed by this work). The method is the base's
([rebasing-a-port-prompt.md](rebasing-a-port-prompt.md)): only what Advanced Warfare needs and the base has in no
form is grafted, one commit a piece. What was done so far and how far the PC build runs is in
[aw-ultimate-notes.md](aw-ultimate-notes.md).

Marked **[INFERENCE]** where derived rather than read, **[UNVERIFIED]** where nobody has checked yet.

## The target (the owner, 2026-11-29)

**A locked 60 frames a second in play, handheld and docked, at real stock clocks**: CPU 1020 MHz; GPU 307.2 MHz in
the hand (460.8 through the official `apm` profile), 768 MHz docked. 30 is not the goal anywhere. The frame budget is
16.6 ms on the CPU and on the GPU, and every hardware run reports where the time goes (ms a frame per thread, GPU ms)
so the distance to 16.6 ms is always known.

- **R5's gate stays** as the first checkpoint: the rebased campaign matches or beats v0.3.0 at the same stock clocks.
- **R8's gate is replaced:** a locked 60 in play in the five benchmark scenes (B1 to B5 of the plan), both modes,
  stock clocks. The plan's "locked 30" is void.
- `main` takes this branch only when the rebased build beats v0.3.0 at stock and the owner says so.

## Lineage

aw-nx is not one of the ports the base took work from, and shares no ancestor with it: its runtime is
aw-recomp's (XenonRecomp code generation, its own kernel, a PM4-level Vulkan renderer on NVK). So nothing of aw-nx is
"already in the base in a later form" by descent; list b below is by function only.

## What the base provides (checked in this tree unless marked)

| Part | Where | Checked how |
|---|---|---|
| ReXGlue SDK 0.10.0 with the Horizon layer: kernel, XAM, VFS (host folder, disc image, STFS container devices), XEX loader with update patches, XMA audio, sockets | `sdk/` | the host build of `rexglue.exe` (790 steps) and the PC build of the SDK; the campaign's run log |
| The code generator and its options | `sdk/src/codegen`, `tools/codegen.ps1` | AW's campaign generated: 35,405 functions |
| Post-codegen passes | `tools/post_codegen.py` | run in full on AW's tree (aw-ultimate-notes.md) |
| The emulated Xenos GPU as a plugin (D3D12 or Vulkan on the PC): the picture reference | `sdk/src/graphics`, `rexgpu-xenos.dll` | the PC run |
| Renut's renderer (D3D hooks, one render thread, plume, deko3d) | `app/src/renut_engine`, `app/thirdparty/plume` | not built yet: `RENUT=OFF` until R3 binds its hooks at XDK 2.0.21256 |
| Hook signature tables | `tools/d3d`, `docs/xdk-notes.md` | read: 2.0.5632, 2.0.6534, 2.0.11164 only. **None for 2.0.21256** |
| Shader chain (XenosRecomp, DXC, SPIRV-Cross, uam, DKSH cache) | `tools/switch_shaders.ps1`, `tools/deko3d_*.py`, `app/thirdparty` | not run yet (R4) |
| Machine copies, the guard, PC verify; LTO and PGO | `tools/localize_native.py`, `tools/run_pc_verify.ps1`, `docs/building.md` section 4 | not run yet (R8); the lists are empty |
| Profilers, the 10-second lines | `app/src/profiler` | [UNVERIFIED] on this game |
| Console tooling | `tools/switch_remote.py`, `sdk/src/ui/switch_saltynx.cpp` | not run |
| DLC packages read in place from a folder | `app/src/renut_engine/dlc_install.cpp` (`renut_dlc_folder`) | the campaign run mounts the Install Disc's two packages through it |
| Disc and package tools | `tools/extract_iso.py`, `tools/stfs_extract.py`, `tools/xex_info.py` | run on both AW discs' executables and the title update |
| The in-game menu, guest sign-in, memory governor, pooled guest stacks, LZ4 game files | the base's ports | [UNVERIFIED] on this game |

## The base's Katamari layer, which goes

| Piece | State |
|---|---|
| `app/src/cpu/katamari_wmv_ffmpeg.cpp`, `katamari_stage_diag.cpp` (hooks and a pointer at Katamari's addresses) | removed |
| `app/src/cpu/hot/hand.txt`, `localized.txt`, `localized_bulk.txt`, `app/indirect_promotions.txt` | emptied |
| `pgo/`, `pgo-inplace/`, `dist/switch/katamari-nx`, `tools/make_katamari_tomls.py` | removed |
| `app/renut_config.toml`, `config/renut_funcs.toml`, `config/renut_hooks.toml`, `app/overrides.toml` | rewritten for AW's campaign |
| `app/src/katamari_keys.cpp`, `app/katamari_switch*.toml`, `src/katamari_builtin_config.h.in`, the icon, `REX_SWITCH_FALLBACK_EXE`, the `katamari_dlc_unlock_packs` rule in `dlc_install.cpp` | **still there**: the PC build needs the keys file; renamed and re-keyed with the Switch build (R5) |
| `app/src/cpu/hot/banjo_hand_natives.h` (Katamari's natives, unreferenced with an empty `hand.txt`) | still there; goes with R8's first natives |
| `tools/katamari_files.py`, `katamari_shader_files.py` (the shader finder's slot), `tools/renut_hook_map_katamari.txt`, `renut_*_katamari.py` | still there; replaced by AW's fastfile shader finder (R4) and hook map (R3) |
| `docs/katamari-notes.md` | kept as the base's worked example |

## aw-nx v0.3.0, piece by piece

Three lists, as the base's prompt asks: **a** this game's own layer, to graft (re-derived against ReXGlue where it
touched our runtime); **b** general work the base has in some form, left behind; **c** general work the base has in
no form, grafted or left behind with the reason.

### Whole folders

| Folder | List | What happens |
|---|---|---|
| `XenonRecomp/` + `patches/` (the generator and our patch), `tools/extra_instructions.py`, `runtime/recomp/` | b | Left behind: ReXGlue's generator. The record forms and `vupkd3d128` sites we fixed there are checked in ReXGlue's output instead [UNVERIFIED: not yet looked at site by site] |
| `config/AW.toml`, `AWMP.toml`, `AWMP.tu17.toml` | a | Re-derived into this tree's manifest and configs. Campaign done (R2): the 44 hand boundaries carried (3 dropped as overlapping), the two handler words, setjmp / longjmp |
| `config/*_switch_tables*.toml`, `tools/intext_switch_tables.py` | a | Not carried so far: ReXGlue's own table finder generated the campaign with no table error. The comparison with our lists (plan 3.1) is still to do [UNVERIFIED] |
| `runtime/kernel/` (27 files), `runtime/apu/`, `runtime/guest_memory.cpp`, `runtime/switch/` | b | Left behind: the SDK's kernel, XAM, audio, memory and Horizon layer. `docs/AW-BRINGUP.md`'s "What the runtime needed" is the test list (below) |
| `runtime/gpu/` (8 + 29 Vulkan files), `switch/build_mesa.sh` | b | Left behind: Renut on deko3d. The facts about the title carry (plan 3.3) |
| `runtime/online/` (6 files), `relay/` | c | Graft as a unit under the SDK's `xam_net.cpp` / `xsocket.cpp` (R6); the relay server is not touched. Take `main` at `36acd8b2` or later: before it the stand-in answered only the disc's `playlists.aggr` and `social.cfg`, and title update 17's Xbox LIVE ended in `EXE_DEMONWARE_DISCONNECT` (it asks for `playlists_tu20.aggr` and `social_tu20.cfg`). This branch has no online code yet, so there is nothing to fix here until then |
| `runtime/install/`, `switch/launcher/` | a | Re-derived (R9): the base has `extract_iso.py` / `stfs_extract.py` and reads packages in place; the launcher's flow and the SD folders stay |
| `runtime/android/`, `runtime/pgo/`, `android/`, `launcher/` (PC) | - | Not the Switch port's: left behind |
| `tools/xdvdfs.py`, `tools/aw_dlc.py`, `tools/extract_shaders.py` | a | The shader extractor's rules become the port's shader finder (R4); the disc tools only where the base's do not handle a case |
| `switch/builder/`, `switch/setup.sh` | a | Re-derived (R9): the base builds on Windows with clang; the player's one-command build is rewritten |

### Every `runtime/*.cpp`

"AW" names the executables whose block of `runtime/title.h` defines an address the file uses at `120f05c` (sp the
campaign, mp the disc's multiplayer, tu17). A file with none is compiled into aw-nx but does nothing in Advanced
Warfare today, whatever the plan's section 3.4 assumed.

| File | AW | List | What happens |
|---|---|---|---|
| `aw_bots.cpp` | mp, tu17 | a | Graft (R6): guest-level, the lobby's own bot rules |
| `aw_server.cpp` | mp, tu17 | a | Graft (R6): the host's patience |
| `aw_unlock_all.cpp` | mp, tu17 | a | Graft (R6) |
| `aw_update_language.cpp` | tu17 | a | Graft (R7) |
| `checkpoint_save.cpp` | sp | a | Test first (R2 checklist: checkpoints reach the save); graft the hook if the SDK's content path loses it |
| `field_of_view.cpp` | sp, mp, tu17 | a | Graft as guest hooks, after the stock baseline (a named config) |
| `mouse_look.cpp` | sp, mp, tu17 | a | Left behind on the Switch (no mouse); the addresses stay in the notes |
| `weapon_timing.cpp` | mp | a | A trace only: left behind |
| `image_move.cpp` | sp, mp, tu17 | a | Re-derive on Renut (R3 / R5): the streamed images' move must mark Renut's store cards. Test first in Seoul |
| `shader_preload.cpp` | sp, mp, tu17 | b | Left behind: Renut's shader package and DKSH cache are made ahead (R4). Its hook address is where the shader census can listen |
| `model_detail.cpp`, `render_size.cpp` | sp, mp, tu17 | a | Not grafted at first (picture-changing); the base has dynamic resolution. Back as named configs after the baseline |
| `shadow_resolution.cpp`, `texture_filtering.cpp`, `adaptive.cpp`, `adaptive_governor.cpp` | none | b | Left behind: renderer-side options of our Vulkan renderer; the base has its own keys |
| `movie_trace.cpp` | sp | - | A trace: left behind |
| `console.cpp`, `console_queue.cpp` | sp, mp, tu17 | c | Graft (R6): the command buffer feed the bots, the launcher's hand-over and the tests use |
| `engine_log.cpp` | sp, mp, tu17 | c | Graft early (R2 follow-up): the title's own Com_Error / print output in our log is the fastest diagnosis |
| `crash.cpp`, `watchpoint.cpp`, `predicate_waits.cpp`, `stutters.cpp`, `pacing_trace.cpp`, `report.cpp` | - | b | Left behind: the SDK's exception handler, the base's profilers, stall watch and 10-second lines |
| `player.cpp` | sp, mp, tu17 | c | Graft when the benchmark scenes need a scripted walk (R5): the base has `input_script` only |
| `disconnect_reason_format.cpp`, `glass_piece_count.cpp`, `migration_state_size.cpp`, `script_save_ids.cpp` | sp, mp, tu17 | a | Graft (R6): guards on data from another copy or a save |
| `huffman_overflow.cpp`, `joinparty_overflow.cpp`, `party_slot_count.cpp`, `partystate_fragment_index.cpp`, `playlist_map_index.cpp`, `snapshot_delta_field_index.cpp`, `snapshot_entity_count.cpp`, `hud_elem_field_index.cpp`, `sv_command_time_format.cpp`, `sv_reliable_freeze.cpp`, `relay_reflection.cpp`, `client_packet_sender.cpp`, `command_dvars_from_host.cpp`, `active_action_exec.cpp`, `map_name_command.cpp`, `ui_directive_overflow.cpp`, `unsigned_fastfiles.cpp`, `coop_frame_client.cpp`, `coop_frame_size.cpp`, `coop_slot_index.cpp` | none | - | No Advanced Warfare address at `120f05c`: nothing to graft. Where AW has the same fault, the address is found first (R6) |
| `network_version.cpp`, `version.cpp` | none | a | The version gate: no AW address in `title.h` today [the plan's 4.3 says three hooks: to be settled in R6 against Android's AW build before any crossplay claim] |
| `bots.cpp`, `map_vote.cpp`, `match_options.cpp`, `custom_map_list.cpp`, `camo_packs.cpp`, `mw3_*.cpp` (6), `mods.cpp`, `mods_gsc.cpp`, `menu_pointer.cpp` | none | - | Other titles' features: left behind |
| `friends.cpp`, `guide.cpp`, `presence.cpp`, `signin.cpp`, `screen.cpp`, `png.cpp`, `settings.cpp` | - | c | The runtime's own screens (sign-in, friends, guide). The base has its game menu and guest sign-in; what the online service needs of these is grafted with it (R6), the rest left behind |
| `main.cpp`, `platform.cpp`, `cpu_level.cpp`, `guest_memory.cpp` | - | b | Left behind: the SDK's entry and memory |

### Every block of `runtime/title.h`

| Block (lines at `120f05c`) | Addresses | What happens |
|---|---|---|
| `AW_TITLE` (538-679), the campaign | 46 | Carried as they are (the addresses are the game's) into this tree's hook files as each hook is grafted. Renderer ones (the GPU wait poll, the shader hand-over, the device structure from the flip writer, VdSwap's caller, XModelGetLodForDist, the image pool's move) are the starting points for binding Renut in R3 |
| `AW_TITLE_MP` (341-537), the disc's multiplayer | 65 | The same, in R6: bots, the match rules' bot defaults, unlocks, the server's patience, the aim trace, field of view, effects on a tag |
| `AW_TITLE_TU17` (64-205), title update 17 | 56 | The same, in R7: found again in the patched image; the fastfile database for the language fix, the net-const-strings lists |
| The shared tail (2366-2471): `T_DEV_*` defaults, protocol numbers, the split-game table | - | The protocol half goes with the version gate (R6); the rest was our runtime's |
| The other titles' blocks (BO3, COD4, MW3, MW2) | - | Not this port's |

### The kernel checklist (plan 3.2), against the SDK

Each stopped Advanced Warfare on our runtime. On ReXGlue each is a test; state after R2's first PC runs is in
[aw-ultimate-notes.md](aw-ultimate-notes.md).

1. Storage for the imported kernel variables (`VdGlobalDevice`, `VdGpuClockInMHz`, `KeCertMonitorData`, ...).
2. `NtCreateSemaphore` with four arguments (XAudio2's worker semaphore).
3. The XAudio2 driver callback handed the address of its context word.
4. `XamUserGetDeviceContext` failing for players who are not signed in.
5. The imports list: `XMsgStartIORequestEx`, `XAudioGetSpeakerConfig`, `XamVoiceIsActiveProcess`, `XamGetLocaleEx`,
   `XamBackgroundDownloadSetMode`, `KeQueryBasePriorityThread`, the six `XAudio*Ducker*` calls.
6. The kernel objects' lock under load, the sound thread's priority and pacing, sockets off the game threads.
7. Checkpoints written to the save, the campaign-to-multiplayer hand-over, the "corrupt Content Pack" notice.

## The three programs

The base's post-codegen works on one flat `app/generated` (one module). Decision for now: **one generated tree at a
time, chosen by the manifest**, the campaign first; the multiplayer and title update 17 get their own manifest,
config folder and generated folder in R6 / R7 (bo2-360-nx's precedent: two NROs from one tree), with
`post_codegen.py --gen` per folder. Not built yet, so not proven.

## The player's install and the keys

The rebased build must update a v0.3.0 install in place: `sdmc:/aw-nx/` (game files, saves, `aw.log`),
`sdmc:/switch/aw-nx/aw-nx.nro` (the launcher) and the three game programs' names. v0.3.0's settings are `MW2_*`
lines of an `.env`; the base's are toml keys. The table of each v0.3.0 line, its base equivalent and what the
rebased build does with the old line is in [aw-ultimate-notes.md](aw-ultimate-notes.md).

## Licence and credit

The base is GPL-3.0 (`LICENSE`); ReXGlue's SDK keeps its BSD-3-Clause licence (`sdk/LICENSE`); reNut's renderer has no
licence file and is used with permission (ChanseyIsTheBest, to the owner, 2026-11-29; the base's own notice credits
reNut and masterspike52). `THIRD_PARTY_NOTICES.md` and the README carry the
credit. Nothing made from the game is committed: `.gitignore` keeps out `app/assets`, `app/generated`, `out/`,
`app/out/`, every `.xex`, `.iso`, NRO, shader package and cache.
