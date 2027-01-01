# Changelog

aw-nx, Call of Duty: Advanced Warfare on the Nintendo Switch. The Android
port's changes, which this fork shares its runtime with, are in
[docs/CHANGELOG-android.md](docs/CHANGELOG-android.md) and in
[aw-recomp](https://github.com/yassinsolim/aw-recomp/blob/main/CHANGELOG.md).

## Unreleased

- **The renderer's threads wake each other only when there is something to
  wake for.** The compiler's library knows no Horizon call for a thread
  waiting on a word, so its stand-in took a lock and a condition variable
  shared by address, and a thread waiting for the recorder was woken at every
  Vulkan call made until its own came. They wait on Horizon's own call now
  (`runtime/word_wait.h`): the recorder wakes a waiting thread once, for the
  call it waits for; a segment's boundary decided before the recorder is
  there wakes nobody (`runtime/gpu/vulkan/segment_gate.h`); nor does a report
  of the command stream that no thread of the title waits for. Nothing drawn
  changes. On a PC, with the library's stand-in and 6,000 calls a frame that
  the recorder is slower at than the renderer: 1,000 sleeps and wakes a frame
  to 2. Built and linked for the Switch, **not run or measured on one yet**.

- **A choice, off.** `MW2_WATCH_SHORT=1` has the write watch ask a range of
  four to fifteen pages at once, where `MW2_WATCH_WIDE` leaves it to be asked
  a page at a time (about 5% of the renderer's thread in Terminus). The
  answers were the same over 400,000 made-up ranges under qemu-aarch64. Off
  until a console has measured it: `short` is an arm of `MW2_PLAY_TURN`.

- **Exo Zombies that cannot start says why, instead of opening the
  campaign.** With a Compatibility Pack missing or damaged, title update 17
  stops while Exo Zombies loads and asks for the campaign, and the launcher
  went along with it. It now stays, with the game's message and the names of
  the packages missing from `sdmc:/aw-nx/dlc`, and leaves nothing behind for
  the next game started, from the launcher or from a forwarder. With
  Multiplayer version set to the title update, Exo Zombies is not started
  while a package is missing.

- **A copy of a whole picture is handed over, not made.** Where the title
  resolves a surface it then clears or draws over, the texture takes the
  surface's image and the surface another (`MW2_CHIP_CUTS=exchange`), and where
  the scene is drawn smaller than the title asked, the copies its last effects
  read stay at that size (`parts`; not the same picture to the bit: they are
  read with one filter instead of two). In turns inside one launch on a Switch
  OLED at stock clocks: Terrace 0.46 +- 0.07 ms a frame, Exo Zombies
  0.83 +- 0.25.

- **The finished frame goes to the window once.** The display's colour table
  is applied in the pass that writes the window, and worked out as the curve it
  is instead of looked up three times a pixel (`MW2_CHIP_CUTS=straight`; a
  pixel is at most one step of 255 beside the table's). In turns inside one
  launch, the chip's time a frame at stock clocks: Terrace 16.8 to 15.8 ms,
  Exo Zombies 19.1 to 18.1, Terminus 25.4 to 23.5.

- **Pixel shaders ask the chip for a texture directly.** The renderer hands
  them the texture and sampler numbers the hardware takes, instead of a place
  in a table of the driver's to read them from (`MW2_TEXTURE_HANDLES=0` for the
  table; needs this repository's Mesa patch). 126 of the title's pixel shaders
  compile to 414 instructions on average, from 528, together with the gamma of
  a texture read worked out in fewer. Not measured apart.

- **The words of a vertex are fetched together.** NVK checked each word of a
  vertex against the end of its buffer with a branch of its own; one check
  serves the whole vertex (`switch/patches/mesa-mw2nx.patch`). The world's most
  drawn vertex shader is 231 instructions, from 291.

- **A first launch shows its walls sooner.** After an update that changes the
  shaders every pipeline is made anew, and on the console one draws without
  colour until its final link is in. That work had only what time the title's
  threads left; it takes its share now once a link is a second late.

- **The game's own code runs in fewer instructions.** The recompiler keeps a
  guest register in memory across every instruction; where no other function
  can see it, it is a local variable now (more than half of all their uses),
  so the compiler keeps it in a processor register (`LOCAL=1`,
  `tools/local_registers.py`). Turning a vector's bytes round, and packing and
  unpacking normals, are operations the compiler knows (`VECTORS=1`,
  `switch/ppc/guest_vector.h`), and stores to a thread's stack are not marked
  for the write watch (`AW_NX_SP_UNMARKED=1`). Every function of the campaign
  and of multiplayer was run in both forms on made-up memory and registers:
  eight differ, in the sign or payload of a NaN they store. Terrace on a
  Switch OLED at stock clocks, one launch each on the same slot: 28.8 to
  28.0 ms a frame. `switch/setup.sh` builds so unless told `--build plain`.

- **Single-precision arithmetic stays in single precision.** The recompiler
  computes a guest's `fadds` in double precision and rounds; where every
  operand is a single already, and the result is the same bits, one
  single-precision instruction does it (`SINGLES=1`, `tools/single_floats.py`;
  83% of multiplayer's scalar floating point). Every function was run in both
  forms: 6 of multiplayer's 41,118 and 8 of the campaign's 40,005 differ, in
  the last bit of a value or in a NaN's sign. Terrace at stock clocks, against
  two launches without it: 24.3 and 24.5 to 23.7 ms a frame.

- **The renderer's thread looks things up less.** Pipelines, a shader's forms
  and fetch constants that are those of the draw before are found without a
  lock or a map, and it asks the chip whether a frame is finished every
  500 µs at most. Not measured apart.

- **Multiplayer's own code is compiled with a console's counts as well**
  (`switch/pgo/awmp17.profdata`, Terrace and Exo Zombies), and the campaign's
  are recorded again from its present form. Not measured apart.

- **Four of the game's busiest routines are the host's own code.** The walk
  that finds what of a map is in view, its two copies of memory and the sort
  of the streamed images by priority (`MW2_NATIVE_ROUTINES=0` for the title's own). The
  results are the same bits: each was compared with the originals of all
  three executables. The two taking turns every 45 frames inside one launch
  on a Switch OLED at stock clocks: Terrace 27.7 to 26.6 ms a frame, Exo
  Zombies 25.4 to 24.9 (the second copy, the sound's, came later and was not
  measured apart).

- **Small things far off are not drawn, on the Switch.** A map's own fixed
  models (props, litter, cables, plants) that would be fewer than 24 lines
  tall in a 720-line picture are left out. It shows: they come in as the view
  nears them. Players, weapons, vehicles, effects and whatever a script moves
  are never left out. `MW2_SMALL_MODELS=0` draws everything. In turns inside
  one launch: Terrace 0.8 ms and 168 draws a frame, Exo Zombies 1.4 ms and 277.

- **What to stream is worked out every second frame, on the Switch.** The title
  gives every texture and mesh in view a priority each frame and sorts them
  all. It leaves a pass out by itself where the last is not finished; that is
  used for every other frame (`MW2_STREAM_EVERY=1` for every one). A surface
  may sharpen a frame later. Terrace in turns inside one launch: 26.8 to
  26.1 ms a frame.

- **Near surfaces are drawn once a frame, not twice.** The title draws near
  opaque surfaces for their depth alone before it draws them in colour, which
  spares a console's pixels; on the Switch the extra draws cost more than the
  pixels do. `MW2_DEPTH_PREPASS=none` asks the title for none of it through
  its own console, and is the Switch's default (`near` keeps the title's).
  Terrace on a Switch OLED at stock clocks, the two taking turns every 45
  frames inside one launch: 2766 to 2259 draws and 30.6 to 29.0 ms a frame.

- **The game's idle workers sleep.** Between jobs its worker threads turned
  round and round on the job list, on cores the renderer and the game's own
  thread were waiting for (7% of all processor time in Terminus). They nap
  100 µs between looks now (`MW2_JOB_NAP=<µs>`, 0 as before). Same Terrace
  run: a further 0.7 ms a frame.

- **The game keeps off the core Horizon keeps for the system.** Where a loader
  let it, it ran on the fourth core as well; it uses cores 0 to 2 now unless
  `MW2_CORE3=1` asks for the fourth.

- **A choice, off.** `MW2_CLOCKS=gpu384` asks the system for its own 384 MHz
  handheld configuration (a game that asks for nothing gets 307.2 MHz), and
  gives it back at exit.

- **The campaign's own code is compiled with what a console counted of it.**
  `switch/setup.sh` builds a title's recompiled code with its counts where
  `switch/pgo/` has them (`aw.profdata`, Terminus on a Switch OLED), with
  calls straight to the functions nothing hooks and the generated files
  optimised together (ThinLTO). Terminus at stock clocks, one launch each on
  the same runtime: 28.9 to 30.8 fps on average, 30.8 to 28.8 ms at the
  median. Direct calls and ThinLTO without the counts gained nothing.
  `setup.sh --build plain` builds as before. Every build, plain ones too, now
  gives a negated multiply-add's NaN the sign the Xbox 360's processor does
  (`switch/ppc/guest_fp.h`).

- **The world takes the chip a sixth less time in the campaign's heaviest
  scenes.** A vertex shader wrote every output its pixel shader has a register
  for, and those registers are its scratch as well: 12.6 vec4 outputs a pixel
  shader in the campaign and 11.4 in multiplayer, where the pixel shader can
  still see 6.4 and 5.7. It now writes those alone
  (`runtime/gpu/vulkan/interpolator_live.h`, part of `MW2_LEAN_VS=1`, the
  Switch's default). Terminus on a Switch OLED at stock clocks (the chip at
  307.2 MHz), the two taking turns inside one launch: the chip's 41.3 to
  34.2 ms a frame at 4,000 draws and more, 33.4 to 28.4 over the run. The
  frame there takes what it did, for the renderer's own thread holds it back
  (49 ms); where the chip does, the frame gains.

- **The shaders that cost the most get their lean form first.** `MW2_LEAN_VS`
  draws a vertex shader in the module that fits everything until the
  optimiser has linked the form of it that fits the draw, and the optimiser
  took those in the order they were first drawn: a costly one could wait
  behind hundreds that hardly draw. It takes the one the most indices were
  drawn without next (`order::Heaviest`, `tests/job_order_test.cpp`).

- **Sounds start without setting a decoder up, and without the end of another
  sound.** Every sound of another rate or channel count than the last one its
  hardware context played opened an XMA decoder, which builds its transforms'
  tables. Decoders are kept and handed on by kind now
  (`runtime/apu/decoder_pool.h`), and decoding itself is cheaper
  (`third_party/ffmpeg-xenia/CMakeLists.txt`). A context given to a new sound of
  the same kind also kept the last half frame of the old one and mixed it into
  the start of the new: FFmpeg's codec had no flush, so the call that should
  have cleared it did nothing. Checked on 133 pieces of the game's own sound
  files: a flushed decoder gives the samples a new one does, and the new code
  those of the old, on Arm to the last digit of a float. In Terminus on a
  Switch OLED at stock clocks the sound's threads took 41% of a core, against
  52% and 59% in two launches before the change.

- **The frame log no longer holds up the frames it times.** `MW2_FRAME_LOG`
  (off unless asked for, so nothing changes for players) wrote its lines to
  the SD card from the renderer's thread: in one Terminus run on a Switch
  OLED at stock clocks the world frames that wrote took 194 ms and the others
  36. A thread of its own writes them now, once a second, and those frames
  take what the others do (39 and 40 ms). The bursts of long frames noted
  under the recorded profile below came from runs with the log on, and this
  is probably what they were.

- **Exo Zombies no longer starts as plain multiplayer when the SD card is full.**
  The launcher left the game's launch data (what names the zombies mode) in
  a file written in place; a card that could not take it left an empty or
  short file, and the game started the multiplayer menu as if that had been
  chosen, with no word of why. The file is now written whole or not at all,
  and a start it cannot write stays in the launcher with the reason shown.
  Checked on the PC (`launcher-env` test) and by building the launcher; not
  run on a console.

- **The launcher says so when the SD card will not take the settings at a start.**
  Pressing Campaign or Multiplayer saved `.env` without looking at the result:
  on a full or locked card the game started on the settings of an earlier
  save and nothing said why a choice had not taken. The launcher now stays on
  its screen and shows that `.env` could not be written, with the settings
  and the last game's log as they were. Checked on the PC (`launcher-env`
  test) and by building the launcher; not run on a console.

- **The runtime is compiled with a profile recorded on the console: the
  renderer's thread takes 9-16% less time a frame in multiplayer.** GCC lays
  the runtime out and inlines by how often each branch ran in play
  (`AW_NX_PGO=use`, the Switch's default; the counts are in `switch/pgo/`,
  [docs/building.md](docs/building.md#the-runtimes-profile)). Switch OLED,
  stock clocks, 26 December 2026, each build run in turn: Terrace, standing,
  about 2820 draws, 31 to 36 fps (thread 33.3 to 28.0 ms, two runs each, on
  0.3.6); Sideshow, which the profile was not recorded on, 50.7 to 52.1 fps
  (18.1 to 16.4 ms, two each); Exo Zombies at 2000-2250 draws 33.6 to 34.7
  fps (27.8 to 24.8 ms, one each); Terminus at 4000-5000 draws 17.6 to 19.4
  fps (56 to 47 ms, one each). Where the graphics chip holds the frame the
  thread's gain is not seen in the frame rate. Some runs of both builds have
  bursts of long frames that are not explained. Seoul's street was not
  measured: reaching it takes a player.

## 0.3.6

- **A save cut off before it was finished is replaced by the one before it.**
  A save empties its package after moving the old one to `<name>.bak`; if the
  run ended inside the write (the HOME menu's close, a flat battery, a crash),
  the next run found the cut-off save and nothing put the backup back. The
  package is now marked `<name>.writing` from the mount until the title
  closes it, and a run that finds the mark before mounting renames
  `<name>.bak` back over `<name>`; the cut-off package is kept as
  `<name>.partial` until the next recovery. Each step is synced to storage in
  order, so a power cut cannot keep a mark whose close happened. Deleting a
  save removes the backup, the partial and the mark too, and moving a
  player's data to another number recovers it first and carries the backup
  along (`runtime/kernel/save_package.h`, `tests/save_package_test.cpp`,
  [docs/saves.md](docs/saves.md)). With no backup (a first save cut off) the
  package is left for the game to judge. Not run on a console: the old
  failure is read from the code, not seen on hardware.

- **A title update or pack the setup left short on the SD card is copied
  again.** `switch/setup.sh` and `switch/windows/build.ps1 -CopyGame` passed
  over any package whose name was already in the card's `dlc` folder, so one
  a run left short -- the card filled up, the reader was unplugged, the run
  was stopped -- stayed short however often the setup was run again: the
  launcher does not count it and the game refuses it ("is incomplete").
  A package is now kept only when the card's copy has the same size, and
  copied again otherwise (`switch/sd_copy.sh`, `tests/sd_copy_test.py`).

- **A Compatibility Pack or title update only partly on the SD card is no
  longer counted as installed.** A copy from a PC that stopped part-way, or
  the `.part` that Install from disc leaves when the console loses power, has
  its header and file table but not all its blocks. The launcher counted it,
  so it showed the pack as present and "auto" started the updated
  multiplayer, which then refused the package ("is incomplete") and stopped
  at its menu. The launcher's scan now applies the game's own rule: the last
  of the blocks the header names (`0x395`) must be in the file
  (`switch/launcher/content.cpp`, `tests/launcher_content_test.cpp`). Whole
  packages are unaffected: the rule was checked against fifteen real ones
  (map packs, Compatibility Packs, two title updates), each of which ends
  exactly at its last block.

- **Multiplayer and Exo Zombies keep draws' indices from frame to frame by
  default** (`MW2_INDEX_CACHE`), in place of `MW2_BALANCE`, which left them
  converted at every draw while the renderer's thread and the graphics chip
  were about level. Standing in Exo Zombies' first round at the console's own
  clocks, four alternated pairs of launches (23 December 2026): 34.6 to 35.4
  frames a second, the renderer's thread 28.0 to 26.9 ms a frame, the chip
  unchanged, no picture difference seen in the screenshots, no fault.
  Multiplayer was run once with it (no fault) and not compared in pairs.
  `MW2_INDEX_CACHE=0` in `.env` turns it off; the campaign is unchanged.

- **The write watch asks sixteen pages at a time in multiplayer and Exo
  Zombies too, and a range's last pages with them.** In a run of Exo
  Zombies at the highest clocks (22 December 2026) the renderer's thread
  held the frame: 18.6 ms of the frame's 19.8, the graphics chip's 15.2,
  the game's own figures over 97 s of play. The profile of that run is
  115 s long, about 67 s of it play, and about 8% of that thread's running
  samples in it were in the tables that say whether a page of guest memory
  was written since the renderer last read it, asked one page at a time
  (about 5% of the thread's samples for textures, the rest for vertex
  windows and index ranges). The campaign already asked sixteen pages at
  once (`MW2_WATCH_WIDE`, 0.5 ms of that thread's frame at Atlas's
  funeral); multiplayer and Exo Zombies now do by default as well, and the
  pages past a range's last whole sixteen, which were still asked one by
  one, are asked with the sixteen that end at the range's last page. The
  answers are meant to be the same ones, so the picture should not change.
  What is tested in the repository is the walk over a range, which pages
  are asked as a sixteen and where the page-at-a-time loop takes over
  (`tests/watch_wide_test.cpp`), and that the player's
  `MW2_WATCH_WIDE=0` is kept (`tests/switch_defaults_test.cpp`). The NEON
  half, which reads the sixteen pages' states, bytes and stamps at once, is
  built for the Switch alone and is not compiled by any test in the
  repository; a review ran it under qemu-aarch64 outside the repository and
  found no wrong answer. On a Switch (multiplayer with bots at stock clocks,
  two runs of the main branch and two of this change, 22 December 2026) the
  renderer's thread took 10.8 and 11.1 ms a frame with the change and 12.1
  and 14.5 ms without, at 53.6 and 55.8 against 52.6 and 55.7 frames a
  second: no frame-rate gain beyond the spread of the runs. One run of the
  change with `MW2_WATCH_WIDE=0` took 15.3 ms. The screenshots showed no
  picture fault. Exo Zombies and the highest clocks were not run with the
  change. `MW2_WATCH_WIDE=0` in `.env` turns it off.

- **Online player files (stats, rank, loadouts) survive losing power in the
  middle of a save.** On the Switch a save moves the old file to
  `<name>.bak` and then the new one into place; a power loss between the two
  left only the `.bak`, the title was told "no such file" and its next upload
  wrote over the backup. The backup is now put back under its name before
  the player's files are read, as the profile and achievements already did,
  and removing a file removes its backup first
  (`runtime/online/demonware.cpp`, `tests/demonware_test.cpp`). One thing to
  know: a file removed by an earlier build keeps the `.bak` that build left,
  and comes back as it was one save before its removal.

- **A GPU experiment can begin some way into the run**
  (`MW2_GPU_EXPERIMENT_AFTER=<seconds>`, an internal switch, off by default;
  without it the drawing is the same). `MW2_GPU_EXPERIMENT` then begins that
  far into the run instead of at the first draw and logs once the frame and
  time it began at, so one launch holds the same play without the experiment
  and then with it. On a Switch (Exo Zombies, one run each) `scissor` and
  `trim` both began at 178.0 s where 178 was asked for. The rule is checked on
  the PC by `tests/experiment_gate_test.cpp`. With `MW2_TIME_DRAWS=1` the log
  now also says, once for each group of draws, what the group's first draw is:
  its pixel shader, primitive type, index size and the title's depth, blend
  and mode control registers.

- **A build option leaves the watch's mark off the guest's stack stores**
  (`AW_NX_SP_UNMARKED`, off by default, so nothing changes in a normal build).
  On the Switch every guest store clears a byte that tells the renderer the
  memory was written; stacks are in memory the renderer never asks about, so
  with the option the stores at an offset from r1 skip it. On a Switch (Exo
  Zombies, two runs each way, scene size held) the frame rate did not change
  beyond the spread of the runs (34.0 and 33.6 fps with it, 34.8 and 32.3
  without); the frames waited for the graphics chip, and the processor time
  saved was not measured.

- **Campaign: on hardware thread 1 the menus' Lua collection job tries the menus' lock and no longer waits for it with the database thread's gate shut.**
  A Save and Quit stalled on the loading screen in 4 of 116 runs on the
  Switch. The thread dump of one of them (the other three have none) shows
  the game's own threads waiting for each other: the main thread, holding
  the menus' lock, for an asset; the database thread for the gate, which only
  threads on its hardware thread open; the job worker on that hardware thread,
  in the collection job, for the menus' lock. There the job now tries the
  lock and waits the game's own moment, which opens the gate, between tries
  (`runtime/aw_gate_job.cpp`, `tests/gate_job_test.cpp`). The log says so in
  a bounded number of `lui:` lines: the run's first wait and its length, the
  count of waits at 10, 100, 1000, ..., a wait of 100 moments or more, and a
  wait still going on at its 1000th moment and at each further power of ten.
  With the change, 38 Save and Quit runs on a Switch reached the main menu
  and none stalled; in two of them the log shows the job waiting hundreds of
  moments with the gate open before the menu came. That is too few runs to
  say the stall is gone (about 87 would be needed for a fault of this rate).

- **`MW2_XMA_NEON=1`: the XMA sound decoder's transform and vector loops in
  NEON** (off unless set). On the Switch FFmpeg's decoder was built as plain C;
  the build now carries its aarch64 NEON MDCT and vector routines too, chosen at
  start by the switch. Under qemu on real Advanced Warfare streams 2,753 of
  35.5 million samples differ from the C paths, all by one step of 16 bits.
  On a Switch (Exo Zombies, two runs each way of one program, scene size held)
  one frame decoded in about 70 µs with it and 76 µs without, 7% less; the
  frame rate and the mixer's late frames did not change beyond the spread of the
  runs. Not listened to. `MW2_XMA_STATS=1` logs the time spent in FFmpeg's
  decode.
- **The launcher's settings (`sdmc:/aw-nx/.env`) are saved whole or not at
  all.** The launcher rewrote the file in place at every start of the game
  and every change of a setting; losing power or a full SD card part-way left
  it empty or cut short, and the player name, the relay password and every
  choice were gone. It now writes `.env.tmp`, syncs it, moves the old file to
  `.env.bak` and renames the new one into place, and reads `.env.bak` when
  `.env` is missing; the backup is kept while it is the only copy
  (`switch/launcher/env_file.h`, `tests/launcher_env_test.cpp`).

- **The last campaign mission, Terminus, is no longer drawn nearly black.**
  Within seconds of the start of play the mission's picture went almost
  black on the Switch: the HUD and bright effects could be read and little
  else. Once a frame there, the game sends a clear rectangle that covers a
  960x256 part of the tiles of a 1040x4096 colour surface, and the renderer
  made a clear only when a rectangle covered the whole image, so this part
  was never cleared. A rectangle that covers part of a colour image now
  clears that part; it is the rule the Android port has had since its 0.1.17,
  found there for the same mission. On a Switch OLED: one program
  drew play dark with the rule switched off and lit with it on, the four runs
  of builds without the rule were dark, and the three runs with it, one of
  them this code as it is here, were lit for all of play. Not traced: what
  the game uses that surface for. 0.3.5 listed the dark picture as known.

- **A clear of part of a colour surface counts half pixels, and is not made in
  legacy mode.** Two points from the review of the rule above. The far edges
  of the game's clear rectangle were cut down to whole pixels before they
  were turned into samples, so an edge half a pixel in, on a surface with two
  samples to a pixel that way, lost a sample the rectangle covers: 639.5 by
  359.5 pixels at 4x were 1278 by 718 samples and are now 1279 by 719. Edges
  on whole pixels give what they gave, and a clear of a whole image is made
  as it was. Whether such an edge means the next whole pixel, which would
  make 1280 by 720 and a whole clear, depends on where the game puts a
  pixel's centre; this renderer does not read that, so it is open (the runs
  below logged whole edges only). And a part is cleared by a
  rendering instance, which a run in legacy mode (render passes:
  `MW2_FORCE_LEGACY_RENDERING`, or a device without dynamic rendering) does
  not use: there the part is now left as it was before the rule above,
  instead of an instance being recorded because the device has the commands.
  Not changed: with the scene drawn smaller than its surface, a part clear
  still covers the game's rectangle and more, as on Android; the code does
  not show which part such a clear should have, and a run has to log it.
  For that run, a diagnostic build logs one more line at each such
  rectangle (`clear rectangle:`) in the frames `MW2_TRACE_PASSES` traces,
  which start at the frame `MW2_TRACE_RENDER_AFTER` names: its edges as the
  game sends them, the register with the pixel centre, and the size the
  scene is drawn at; the normal log has nothing new. Run on a Switch OLED
  (21 December 2026, one run each): Terminus is lit at the defaults, with
  the scene held at 58% and with the dynamic scene off; its clear has the
  same edges in all three, 480 by 128 pixels of a surface with four samples
  (960 by 256 samples); the main menu's clear is 640 by 360 pixels (1280 by
  720 samples); no edge on a half pixel was logged, so the half-pixel count
  changed nothing in these runs; a run without the trace switches logged
  none of the new lines. Legacy mode was not run.

- **The script interpreter of multiplayer and Exo Zombies gets the campaign's
  compile-time hint.** On a Switch OLED the Exo Zombies frame rate did not
  change (four runs each way, stock and maximum clocks); the game's Server
  thread used a smaller share of a core (25.3 % to 21.4 % at stock clocks,
  22.9 % to 20.1 % at maximum). One multiplayer match with the hint ran and
  scored; its effect on the frame rate there was not measured.
  `switch/tune_ppc.sh` now marks the dispatch join of
  the interpreter in `ppc_aw_mp` and `ppc_aw_mp_tu17` too: in `awmp17.elf`
  the function goes from 12,904 instructions with 3,050 stack-slot loads and
  stores to 9,246 with 84 (from the join to the table jump: 475 with 387, now
  76 with 4), and in awmp's file compiled alone from 18,294 with 3,860 to
  13,995 with 236. Needs the multiplayer code built again
  (`switch/build.sh` compiles one file). The script now says on stderr when a
  tree does not end with the expected number of marks (the recompiler's
  output changed); the build goes on.

## 0.3.5

- **Setup on a fresh clone gets past the recompiler's build again.** Since
  0.3.4, `switch/setup.sh` on a new clone stopped seconds into its first
  program with `ninja: error: unknown target 'XenAnalyse', did you mean
  'XenonAnalyse'?`: `switch/recomp.sh` asked XenonRecomp's build for a target
  under a misspelt name, on a line that runs only when the recompiler has to
  be built: on a new clone, or after an unpatched `XenonRecomp/` folder has
  just been patched. Running setup again stopped at the same place; a tree in
  which 0.3.3 or earlier had built the recompiler never saw it. The name is
  right again. The clone,
  patch and build of the recompiler are now in `switch/build_recompiler.sh`,
  which `recomp.sh` uses and the `Switch` workflow runs on a clean machine at
  every push, so a wrong word there fails the checks and not a player's first
  build. The Windows builder (`switch/windows/build.ps1`) has its own line
  with the right name and was not affected.
- **Game code from an older release is recompiled, not relinked.**
  `switch/build.sh` skipped the recompile whenever the `ppc_*` folder was
  there, so updating a v0.3.3 tree by `git pull` plus the same `setup.sh`
  linked the old game code again: its clock read was still the raw
  `mrs cntvct_el0` the recompiler's patch exists to replace, and the
  Switch's homebrew context traps on it, so `awmp17.nro` died at its start.
  Every recompiled folder now carries a `.recomp-stamp` of the tools that
  made it (`switch/ppc_stamp.sh`), and a missing or older stamp recompiles
  first (about five minutes); the linked program is checked for raw counter
  reads before it ships (`switch/check_timebase.sh`). The Windows builder
  (`switch/windows/build.ps1`) makes the same two checks.
- **The recompile stamp names the recompiler that ran.** `.recomp-stamp` recorded
  the commit pinned in `build.sh`, not the commit of the `XenonRecomp/` checkout
  that did the work, so after a later bump of the pin an old checkout would have
  produced code stamped as new. `switch/recomp.sh` now stops, before it recompiles,
  when `XenonRecomp/` is at another commit than the pin, with one line naming both
  and what to do: delete the folder so the pinned one is fetched, or set
  `XENON_USE_AS_IS=1` to use the checkout as it is (the stamp then holds its real
  commit, and the next build recompiles again and says why). A `XenonRecomp/`
  folder that is not a git checkout (a copied tree) works as before and is stamped
  `unknown`, which counts as current; so is a checkout that git cannot read
  (git missing, or refusing the folder's owner), with git's own message on one
  line. The stop and the other special cases are tested with script tests
  only; full builds from a new clone, where the checkout is at the pin, have
  run, and their programs have run on a console.
- **Save and Quit works in a campaign level started from the console.** Advanced
  Warfare keeps, in its 1016 bytes of launch data, the storage device each
  controller saves to; a level started with `devmap` before any menu has none
  chosen, and the title answers Save and Quit with "Unable to Write to Default
  Save Device". The port now fills the empty entries with the one device there is
  (the hard disk) as the title starts (`kernel::SeedSaveDevices`, shared with the
  Modern Warfare 2 hook), and never replaces a choice the title has made. The
  device selector's calls are now in the log. Checked on a console for a
  `devmap` start and for a start from the menus: Resume Game, Save and Quit
  from the pause menu (the save was written and the previous one kept as
  `.bak`), then Resume Game again, which came back to the same objective and
  the same challenge counters.

- **Setting an event lets go the threads that wait on it, even when it is
  cleared straight after.** The title pulses its manual-reset events: it sets
  one and clears it a few instructions later (`NtSetEvent`, then
  `NtClearEvent`). The port's `Set` only raised the flag and woke the waiting
  threads, and each of them looked at the flag again after it woke, so a
  thread that woke after the clear went back to waiting, forever if nothing
  set the event a second time. `Set` now lets go, at the set itself, every
  thread that is waiting on a manual-reset event and one thread on an
  auto-reset event, as the Xbox 360 kernel does; and a thread let go from a
  wait on several objects no longer also takes another object's signal.
  Both are covered by `kernel_objects_test`, whose new cases abort on the old
  code. Why this was looked at: on a console, Save and Quit from the pause
  menu ended on a black screen instead of the main menu in 2 of 44 runs of
  the code before this change, with one of the title's threads waiting
  forever on an event that had been set and cleared 241,866 times. With the
  change, 24 of 24 runs of the same path reached the main menu. That count
  is too small to say the black screen is gone. In both runs that showed it
  the save had been written and closed before the screen went black, and
  the HOME button closed the game.

- **When Advanced Warfare stops itself with an error, the Switch now says what
  it was, and the launcher has a setting that opens the campaign's missions.**
  The title reports a fatal error (`Sys_Error`, about ninety call sites) by
  writing `e<message>` into its 1016 bytes of launch data and asking for
  `default.xex` again; the port ended the process with exit 0 and a dialog that
  said only that the game had to start again, and a bug report showed an exit
  that looked like a disc change with nothing to say why. The message is now
  in the log (`the title stopped with an error: ...`, which also names the
  last `.ff` an open failed on, so a player's `aw.log` alone says which file),
  in the dialog, on the second line of `next.txt` and on the launcher's
  carrying-on screen. The game's own key `MENU_CONTENT_NOT_AVAILABLE` is
  shown there and in the dialog as "The game could not find or open a game
  file it needs (MENU_CONTENT_NOT_AVAILABLE)."; any other message is shown as
  it is (`runtime/install/launch_data.h`). "Unlock everything" has only ever reached
  the multiplayer's unlock table, so it cannot open a campaign mission such as
  Sentinel, and still does not. The new setting "Unlock campaign missions"
  (`MW2_UNLOCK_MISSIONS=1`, off unless chosen) sends the title's
  `set mis_cheat 1` once, 22 s after the first input poll, which opens every
  mission in Mission Select; choosing an earlier mission asks first and
  overwrites the campaign save if confirmed. The cause of an exit after Utopia
  is not established: no log of that event exists, and no run here has played
  through Utopia. Checked on a console: the error's box and its Details page,
  forced with a map name that does not exist, and the setting from Mission
  Select to the start of play in a later mission (Terminus), with a run
  without the setting for comparison. The script clock of `MW2_CONSOLE` and
  of this setting now starts
  at its first use instead of at the machine's boot.

- **The log says whether Disc 2's install package is there** (issue #6, the
  campaign leaving the game after Utopia). The campaign's Disc 2 content is
  the install disc's package with `dlcinstall2.id`; the game's table reads
  it only when both install packages were mounted and identified. After the
  packages are listed, the log now has one line: both found, or which marker
  (`dlcinstall1.id`, `dlcinstall2.id`) is missing. The probe of
  `dlcinstall1.id` on the second package is the game's ordinary sweep of its
  table, not a fault. Nothing in what the game is given changes
  (`content_route.h`, tested in `tests/content_route_test.cpp`). This does
  not show the cause of the exit itself, which is still open on issue #6.

- **The two ring-consumer levers can be alternated inside one launch**
  (`MW2_LEVER_ALTERNATE=<seconds>`). Launches of one build differ by 31 to
  37 frames a second in Exo Zombies, as much as `MW2_TEXTURE_KEEP` and
  `MW2_REPLAY_LEAN` gain, so pairs of launches could not say whether they
  help. The levers are now read at the start of a batch (`gpu/levers.h`),
  and with this switch both flip together every so many seconds, each window
  logging its frames a second and the consumer's time a frame.
  `MW2_LEVER_ALTERNATE_INDEX=1` alternates the index cache alone instead.

- **The ring replay can keep fewer books** (`MW2_REPLAY_LEAN`). Replaying a
  frame's packets and registers, outside `Draw`, took 4.3 ms of the renderer
  thread's frame in a profile of Exo Zombies; the stores and counts made at
  every packet, for the reports and the hang monitor, were about a tenth of
  that. Lean, the opcode alone is stored per packet and the ring is
  prefetched; the counts in the end-of-run report read zero.

- **A draw can keep a texture slot's answer across the end of a segment**
  (`MW2_TEXTURE_KEEP`). The texture cache's epoch moved at every segment end,
  about 27 a frame in Exo Zombies, so every answer a draw had kept was thrown
  away 27 times a frame and looked up again. An answer from an earlier segment
  of the same frame is now kept, and its first bind in a segment does only the
  two things a lookup owed the segment. The rule and its proof are in
  `runtime/gpu/vulkan/texture_answer.h` and `tests/texture_answer_test.cpp`.

- **The renderer's thread's frame can be read as wait and work, in parts**
  (diagnostics builds). `MW2_THREAD_BUDGET=<frames>` logs two `budget:` lines
  every so many frames: the ring consumer's processor time against the
  frame's wall time, its time in the ring and out of it, each named wait, and
  `Draw` in ten parts; `MW2_DRAW_LIMIT=<n>` drops a frame's draws after its
  n-th, which shows what the title's own threads allow. Exo Zombies' first
  round on the Switch in the hand: the thread works 27.9 ms of a 28.9 ms
  frame and waits 0.4 ms for the chip; with 800 of the 2100 draws made the
  title's threads hold the frame at 20 ms. See
  [docs/switches.md](docs/switches.md).

- **The Switch's clocks no longer stay raised after HOME is pressed in the
  first moment of a loading screen or a movie.** With the console's own
  clocks and Horizon-OC on the console, the game raises the CPU while it
  loads and, in the hand, the graphics chip and the memory while a level
  loads or a movie plays, through Horizon-OC's hoc-clk, and gives them back
  after. hoc-clk takes a request into what it applies, and into what it
  shows, at its next tick, up to 300 ms on. A give-back that came sooner
  after its raise than that (HOME 146 ms after a movie opened, in a test on
  14 December) found no override of the game's there and asked for nothing;
  the raise then landed with the game behind the HOME menu, and CPU 1785,
  GPU 921.6 and memory 1600 MHz stayed for good, in every program, each
  later start of the game taking them for the player's own overrides. Now a
  give-back asks hoc-clk for what it held before also while it still shows
  that, keeps the clock in `sdmc:/aw-nx/clocks.txt`, and looks again a tick
  later, on the way behind the HOME menu and before the game lets go of
  hoc-clk at its end: a rate of the game's that is still there is asked away
  again (three requests in all; then the next start does it, as after a
  fault), and the file goes when none is left. A raise that is on its way
  while the game ends on another thread (a fault there, or an exit) is taken
  back by the thread that asked for it. An override of the player's
  own, one set before the game started or a slider moved while it plays,
  stays as before. A start that undoes what a faulted run left no longer
  reads that rate, which hoc-clk shows for a tick more, as an override of
  the player's. A console the fault has already left raised is not put back
  by this change, since the game cannot tell those overrides from ones the
  player set: restart the console, or set the three overrides back to "do
  not override" in Horizon-OC's overlay, once.

- **Multiplayer and Exo Zombies: three of the campaign's levers for the
  graphics chip on (`MW2_LEAN_VS`, `MW2_POST_SCENE`, `MW2_CHIP_CUTS`).** The
  chip holds these programs' frames back at the console's own clocks as it
  does the campaign's, and the campaign has had the three since December:
  the vertex shaders drawn in the forms made for their draws (the outputs
  their pixel shaders read and no others, no window transform where the
  viewport's is on), the post effects drawn at the scene's size where the
  scene is smaller than the frame (nearly all the time in these two, 58 % of
  its width), and the colour table applied in one pass with no clear of a
  depth target nothing was drawn into. The multiplayer programs had them off,
  for they had not been measured there. On the console at its own clocks
  (handheld, on the charger, 14 December 2026), the three and none taking
  turns in one launch, each pair of turns compared: Exo Zombies' Outbreak (47
  cycles) 28.5 to 21.9 ms of the graphics chip a frame (6.6 +- 0.9) and 30.3
  to 28.0 ms a frame (2.3 +- 0.9), 33 to 36 frames a second on average, the
  seconds under 30 frames a second 44 % to 27 %; multiplayer on Terrace and
  Retreat (77 cycles) 18.9 to 15.1 ms of the chip (3.7 +- 0.3) and 21.4 to
  20.8 ms a frame (0.6 +- 0.3), its slowest seconds not faster, for there the
  renderer's own thread holds the frame back, not the chip. One lever at a
  time, the turns of one lever drew scenes of other sizes than the turns they
  were compared with, so only standing still, where the scene is the same,
  says which does what: the vertex shaders' forms carry most of it. No draw
  is left out or added. Standing still with the scene held at 58 % of its
  width (frames the game dumped, the levers taking turns of eight frames),
  the forms and the colour table change nothing at rest: a frame with them
  on differs from the frames beside it with them off by what two frames of
  one arm differ by (1.1 and 0.9 against 1.0 of 255 on Terrace, three to five
  frames apart). The post effects at the scene's size move the whole picture
  up and to the left, by 1.0 pixel across and 1.1 up on Terrace and 0.6 and
  0.7 at Outbreak's spawn, and the same frames then differ by 2.9 of 255 and
  1.4 (against 1.0 and 0.6); the move is toward where the whole-size scene
  puts the picture, from which the title's own pass at 58 % leaves it 0.7
  across and 0.9 down. A form
  is one more library and pipeline: after eight different maps in one launch
  the heap's gap between its large pieces and malloc's was 119 MB, against
  202 on v0.3.4, and nothing ran out. `MW2_LEAN_VS=0`, `MW2_POST_SCENE=0` and
  `MW2_CHIP_CUTS=0` in `.env` turn them off; one `.env` serves the campaign
  and both multiplayer programs, and the launcher has no setting for them.

- **Clocks: Handheld boost, the graphics chip at 460.8 MHz in the hand (off
  unless you choose it).** In the hand the console gives a game the graphics
  chip at 307.2 MHz, and that is what this game waits for most there: in
  four seconds of five on Retreat with six bots, in a third to a half of
  them on Ascend, in nearly all of Exo Zombies and of the campaign's first
  two levels (the console's runs of 3 and 4 December). The system has a
  setting of its own for the hand that runs the chip half as fast again,
  460.8 MHz with the CPU and the memory as they are, which a game asks for
  through the system's own service: *Zelda: Breath of the Wild*, *Super
  Mario Odyssey* and *Mortal Kombat 11* run so. **Settings, Clocks: Handheld
  boost** (`MW2_CLOCKS=gpu460`) asks for it. It is no overclock: the game
  sets no clock, opens no clock tool's service and needs no Horizon-OC;
  docked play is as it was; a rate you set for the graphics chip in
  Horizon-OC or sys-clk goes over it; and what the console had comes back
  when the game closes, or at its next start if the system ended it. It
  costs battery, as in those games. **No console has run it on this line
  yet**: how many frames it gives, what it takes of the battery, and whether
  the system keeps it in place after sleep and after the dock are to be
  measured; the rules (which setting, what is given back and when) are in
  `tests/clock_choice_test.cpp`. That the system offers it to any game,
  which setting leaves the memory alone, and that the clocks follow the
  request a moment later, are
  [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx)'s findings
  ([THIRD_PARTY.md](THIRD_PARTY.md)).

- **The Switch's close from the HOME menu no longer drops the pipeline cache
  without a word, and its file is never left torn.** Six closes of 3 and 4 Dec
  wrote no cache and logged nothing about it, the one after thirteen maps in
  one launch among them: the 15 MB compiled in its last 911 s were built again
  at the next start. The driver is asked how large its cache is and then for
  the bytes; the shader workers and the optimiser, told to stop at such a
  close and left to finish the pipeline they are in, add to it in between;
  the driver answers that the bytes did not all fit (`VK_INCOMPLETE`), and
  that answer was taken for a failure and the save given up silently. The
  copy now has room for what is added meanwhile, a copy that is short all the
  same is written as the cache it is, and whatever comes of a save that was
  due is a line of the log: written, not begun, given up or failed, each with
  what the file is then. The write has the first 10 of the system's 15 s
  (`MW2_PIPELINE_CACHE_CLOSE_MS`) and is begun whatever the cache's size,
  and one under way -- the close's, or one begun in play as the system asks,
  which took up to 41 s under a level's own reads -- is given up at its next
  4 MB piece, with the file left whole as it was. (It was begun only if it
  would be done by then at 32 MB a second, which refused every cache over 319
  MB: a console's of 325 MB was never written again.) The file is replaced
  through a `.partial` that no start reads, whatever its length, and a `.new`
  that is whole by its name (Horizon will not rename over a file, so the old
  one has to go first): a start removes the one and puts the other in place
  (`runtime/gpu/vulkan/cache_file.h`), and every write is read back before it
  replaces the file (its length, its first and last 64 KB).
  `tests/pipeline_cache_test.cpp` ends a run at every operation of the write
  and of the two starts after it, on a file system that renames over a file
  and on one that will not.
  A write in play that fails (a card with no room, a card that takes nothing)
  is tried again 10 s later, then after twice as long each time, 10 minutes
  at most, and after eight in a row not again before the close: it was tried
  every 10 s for as long as the game ran, with a whole copy of the cache and
  a write up to the card's last free byte each time.

- **The Switch's pipeline cache is a main file and a chain of small deltas
  once it is large, and is written in play at a menu.** NVK answers every
  creation with success, found or compiled (none of 2,559 creations a start
  asked with the compile-required flag said so, and 2,172 of them took 117 ms
  on average), so the phones' answer to a cache that grows, several files
  asked one after the other, cannot work there: a start with the cache in a
  closed file drew nothing for 77 s. One file written whole was left, and the
  real cache of a console that had played for weeks, 341 MB, took 8.3 s of the
  close's 10 to write for 391 KB of growth, and at the next close, the card at
  31 MB a second instead of 41, was given up with 307 of 342 MB written, for
  298 KB. From 16 MB on a write, in play or at the close, is now only the
  objects no file holds yet, found by their keys in the copy of the driver's
  blob, as `<file>.delta`, then `<file>.delta.1` and so on, and a start loads
  them all; it is a start that writes the main file whole again, when the
  deltas together have reached an eighth of it
  (`MW2_PIPELINE_CACHE_DELTA_KB`), and removes them. At the console's own
  clocks the close of a match on that cache wrote its 72 new objects, 317 KB,
  in 72 ms and was done 787 ms after the system asked. In play the cache is
  written at a menu (the lobby, a scoreboard) once 1 MB is unwritten and 120 s
  after the last write, or in a level only when 48 MB are unwritten, in pieces
  with a pause between them while a level is played
  (`MW2_PIPELINE_CACHE_SAFE_POINTS`, `MW2_PIPELINE_CACHE_PACE_MS`), and only
  where the heap has a block for the copy; the log says what was written and
  when. [docs/rendering.md](docs/rendering.md#the-switchs-cache-a-main-file-and-a-delta-and-when-they-are-written)
  has the measurements.

- **Known: the canal ride at the start of Terminus is far too dark.** In the
  last campaign level the scene turns nearly black when the ride begins and
  stays so for most of it; smoke, fire and the HUD keep their brightness.
  0.3.4 shows the same, so this is not new in 0.3.5; the cause is not found
  yet.

## 0.3.4

- **The game no longer ends at its start with an instruction abort on the
  Switch.** The recompiled game code read the console's timebase with a raw
  `mrs cntvct_el0` (`__rdtsc()` in `XenonUtils/ppc_context.h`), and CNTVCT
  access is not enabled for the homebrew EL0 context, so the first `mftb` the
  recompiled code ran trapped at guest entry. The runtime's own timebase was
  untouched because its `steady_clock::now()` compiles to `clock_gettime`, a
  Horizon service. The correction was already in the recompiler patch
  (`patches/xenonrecomp-mw2.patch`, which sends `mftb` to `PPC_QUERY_TIMEBASE()`,
  the runtime's 50 MHz counter over `clock_gettime`); `switch/recomp.sh` applied
  that patch only on a fresh clone of XenonRecomp, so a build that reused an
  existing unpatched `XenonRecomp/`, or a prebuilt recompiler, silently skipped
  it and shipped the trapping read. The build now applies the patch whenever the
  `PPC_QUERY_TIMEBASE` marker is absent from `recompiler.cpp`, rebuilds when it
  does, and fails loudly if the patch will not apply. Verified by disassembly:
  the rebuilt `aw.nro`'s guest timebase function (`sub_8263E7C0`) is
  `bl PPC_QueryTimebase` at both of its timebase reads, with no raw
  `mrs cntvct_el0`.

## 0.3.3

Faster play at the console's own clocks in the campaign: Induction's street
about one to three frames a second faster (it varies between runs; Performance
mode 37 to 40), the same picture.

- **The game's script interpreter runs about five times faster.** The
  bytecode interpreter of the game's scripts (what moves the squad, the
  enemies and the objectives) was 38% of the Server thread's time in the
  street, and a compiler fault made it slow: the function is one loop of
  14,000 instructions whose every opcode jumps back to one place, and the
  compiler moved all of the guest's registers from one stack slot to another
  at each jump, 300 of the 330 instructions run before every bytecode. A
  compile-time hint at the two places it comes back to (`switch/tune_ppc.sh`,
  run by `switch/build.sh` and `switch/recomp.sh`) takes the function to
  11,000 instructions with 29 slot moves, the arithmetic of every opcode
  unchanged. On the console its share of the Server thread went from 23%
  to 4% (sampling, `MW2_PROFILE`), which leaves the processor to the rest of
  the game (every core is at 99% in the street). Needs the campaign's
  recompiled code built again (`switch/build_ppc.sh` compiles one of its
  files).
- **Signed vertex fields cost fewer instructions on the chip.** A model's
  signed 16-bit positions and 2_10_10_10 normals were taken apart with a
  mask, a sign test and a select for every component; one signed bit-field
  extract does the same for every value (`tests/shader_vertex_test.cpp`
  checks all of them). The graphics chip's time a frame at the street went
  from 28.8 to 25.2 ms and at Atlas's funeral from 19.3 to 18.3, with the
  same picture. The first start after the update makes the changed shaders
  again, about ten seconds longer, and the pipelines of the first minutes of
  play are made as they were on a first visit.

## 0.3.2

The sound of the loading films and of the campaign's cutscenes no longer
breaks up, and the first mission loads in about 23 seconds instead of 38.
For those moments only -- the game starting, a level loading, a film with
sound, a cutscene the game draws itself -- the processor is raised, and in
the hand the graphics chip and the memory while a film plays; the console's
own clocks come back as soon as they are over. With Performance mode off,
play itself stays at the console's own clocks, as in 0.3.1.

0.3.1 was prepared but never published, so this release also carries
everything in the 0.3.1 section below: if you are on 0.3.0, update to this
one.

**To update**, build the three programs again from your discs, as for 0.3.1
(`git pull` and `switch/setup.sh` on a PC, or your builder's workflow again),
and copy them over the old ones in `sdmc:/aw-nx/bin`. The launcher has one
new setting, Performance mode (below); copy `switch/aw-nx/aw-nx.nro` too to
have it there, or put `MW2_PERFORMANCE=1` in `sdmc:/aw-nx/.env` yourself.

- **The first mission loads faster.** Induction's loading screen took 23 s on
  the console against 38 s with 0.3.1 (the same console and settings). The
  processor runs at 1785 MHz, Nintendo's highest rate, while the game starts
  up, while a level loads, while a film with sound plays and through the
  campaign's cutscenes, instead of the 1020 MHz every game gets.
- **No more choppy sound in the loading films and the cutscenes.** With 0.3.1
  the game's sound mixer ran late through the whole of the first loading
  screen, the mission's title card and most of the drop pod, about two
  minutes of a launch; now it is on time throughout (1 to 4 late sound frames
  in a launch, against 1,220). Three faults were behind it: the films' decoders ran
  at the sound's own priority and pushed the mixer aside, the films played at
  15 to 25 frames a second instead of 30 because the graphics chip is slow at
  the console's own clock, and every thread that wrote a line to the game's
  log could wait up to half a second for the SD card. The second mission's
  loading film now plays through with at most one short break in the whole
  film (five launches).
- **No break in the sound as a film ends.** Each time a film closed -- the
  start screen's giving way to the loading film, the mission's title card,
  the drop pod's screens -- the sound stopped for a moment: closing the film's
  file takes the SD card 60 to 130 ms while the level is being read, and every
  other thread of the game waited for that close, the one that mixes the sound
  among them. Now only the thread that closes the file waits. Induction from
  the start on the console: the sound ran dry once a launch, as the game
  starts up, against three or four times before this change (at 58 s and
  111 s, and in one launch at 142 s as well); two launches against four.
- **The clocks go up only while you wait or watch.** The processor is back at
  1020 MHz half a second after the loading screen, the film or the cutscene
  ends. In the hand the graphics chip (921.6 MHz) and the memory (1600 MHz)
  are raised only while a level loads, while a film with sound plays or, in
  the campaign, through a cutscene the game draws itself (below); docked they
  are never raised. A pause menu, or one of the game's boxes that holds the
  level, over a cutscene or over a film that plays over the level gives them
  back after 3 seconds and raises them again when the scene goes on. An
  override you set in Horizon-OC's overlay is
  left as it is, and with **Clocks: Nintendo's highest** or **Overclock**
  chosen your choice wins and no boost runs.
- **The HOME menu gives the clocks back.** HOME pressed while a loading
  screen, a film or a cutscene had them raised left them raised behind the
  HOME menu until you came back: the system suspends the game the moment the
  HOME menu comes up, before it could give them back. The game now hears of
  the HOME menu first, gives them back and only then lets the system suspend
  it; back in the game they go up again if the film or the cutscene is still
  on.
- **A little warmer while they last.** The chip peaked at 45 to 47 °C in these
  launches, against 43 °C with 0.3.1. What the raises take of the battery was
  not measured: the console was on its charger.
- **To turn them off**, put `MW2_LOAD_BOOST=0` (all of them),
  `MW2_FILM_BOOST=0` (the film's alone) or `MW2_CUTSCENE_SHARP=0` (the
  sharper cutscenes, below) in `sdmc:/aw-nx/.env`.
  `MW2_LOG_QUEUE=0` writes the log the old way.
- **The multiplayer programs, tried on the console.** Title update 17's ran
  a System Link match on Retreat with six bots for three minutes at 45.5
  frames a second (nx-next's in the same session: 44.6), the map loaded in
  14.4 s (15.2), then it left the match and handed over to the campaign's
  main menu; no crash and no error. The disc's ran two minutes of the same
  match at 42.2 frames a second, its map loaded in 23 s. They raise the
  clocks the same way while a map loads.
- **Docked play, tried with the dock's clocks in the hand.** A docked Switch
  gives a game the CPU at 1020 MHz, the graphics chip at 768 and the memory
  at 1600; set in the hand, Induction's street ran at 40 frames a second
  against 25 at the hand's own clocks, and Atlas's funeral at 53 against 48
  with the scene drawn at 76% of its width there against 58%. The processor
  holds the street back, so its scene stays at 58%. Docked the processor is
  raised for loading, films and cutscenes, and the graphics chip and the
  memory never, as in the code's tests. Not yet tried in a dock.
- **The campaign's heaviest scenes run smoother.** Three changes to how the
  game asks the graphics chip for a frame are now on in the campaign, with the
  same picture: parts of a model wholly outside the view are no longer drawn,
  the after-effects (glow, colour) are made at the size the scene is drawn at
  and stretched once, and two steps the chip did for nothing are left out.
  Inside Induction's drop pod the frame went from 18 to 23 frames a second,
  and Atlas's opening at the funeral from 34 to 40, at the console's own
  clocks. Scenes where the processor sets the pace keep their rate.
  `MW2_VIEW_CULL=0`, `MW2_POST_SCENE=0` or `MW2_CHIP_CUTS=0` in
  `sdmc:/aw-nx/.env` turns one off. Not on in the multiplayer programs, where
  they were not measured; docked play was not measured either.
- **The campaign's heavy scenes run faster again.** Each model's vertex
  program now writes only what the pixels drawn with it read, instead of
  every output for every draw. At the console's own clocks Atlas's funeral
  went from 46 to 50 frames a second and Induction's drop-pod checkpoint
  from 22 to 26, with the same picture, the drop pod's crew close-up
  included. `MW2_LEAN_VS=0` in `sdmc:/aw-nx/.env` turns it off. Not on in
  the multiplayer programs, where it was not measured.
- **Less work for the processor in each frame.** Where the processor rather
  than the graphics chip sets the pace (with the chip's clock raised, as by
  an overclock), the game's renderer spends less of each frame: the
  textures the game lets go are destroyed on a thread of their own, a texture
  the game rewrites in a few places is taken as changed without being read
  whole again, the check of what memory the game wrote looks at sixteen pages
  at once, and, only while the processor holds the frames back, the cull
  checks only the larger parts of models and a model's indices are kept from
  frame to frame. At Nintendo's highest clocks, old and new taking turns in
  one launch, the renderer's frame at Induction's street went from 34.7 to
  28.5 ms and the street from 27.7 to 30.1 frames a second; at Atlas's
  funeral from 17.7 to 13.9 ms and from 49.8 to 53.6 frames a second, with
  the same picture. In the hand at the console's own clocks, where the chip
  sets the pace, the cull and the indices stay as they were.
  `MW2_TEXTURE_DESTROYER=0`, `MW2_TEXTURE_TRUST_WATCH=0`, `MW2_WATCH_WIDE=0`
  or `MW2_BALANCE=0` in `sdmc:/aw-nx/.env` turns one off. Campaign only.
- **Sharper cutscenes in the hand.** While a cutscene the game draws itself
  plays (Induction's drop pod, the funeral that opens Atlas), the graphics
  chip and the memory are raised as for a film, and the game spends them on
  the picture: the drop pod was drawn at the whole 1024x600 instead of 58% of
  it (594x348) for 54 to 55 of its 61 seconds and at 92% for most of the
  rest, and it still ran faster, 52 frames a second against 38 (the crew's
  close-up 57 against 43). The chip peaked at 48 °C against 45 to 46, the
  board at 50 against 48
  to 49. The console's own clocks come back half a second after the cutscene
  ends, or after 3 seconds of a pause over it, and the scene goes back to its
  share at once. Docked nothing changes (not measured there).
  `MW2_CUTSCENE_SHARP=0` in `sdmc:/aw-nx/.env` turns it off.
- **Performance mode (off unless you choose it).** While you play the
  campaign handheld, the CPU joins the existing GPU and memory boost at
  Nintendo's highest clocks: 1785 / 921.6 / 1600 MHz. This helps CPU-limited
  play without lowering picture quality. Short gaps between world frames,
  such as checkpoint writes, no longer send the clocks back to stock
  just as play resumes. A level load, sustained pause or idle world ends the
  play boost; at HOME, when docking or on exit its clocks are given back
  immediately. The usual load boosts and any player-set Horizon-OC clocks
  still apply. Expect more heat and shorter battery life while playing.
- **A sharper picture where the processor sets the pace.** Before the
  Performance mode CPU boost, Induction's street ran at 30 frames a second
  with the scene still at 58% of its width: its size was
  chosen for a frame every 16.7 ms that the processor never kept. A frame of
  play is now given what the game's renderer takes of the processor, up to
  33.3 ms, where that is longer, and the scene is drawn larger in that time
  at no frame's cost: on the console, in Performance mode at the street with
  the full after-effects and twice the shadow maps' size, the scene was drawn
  whole in every frame against 84 to 100% (92 on average) before, at the same
  36.4 frames a second. At the console's own clocks, where the graphics chip
  holds the frames back, nothing changes: Atlas's funeral (48 frames a
  second), the street and Induction's opening drew as before.
- **A larger picture in the street at the same speed.** At the console's own
  clocks the 3D scene is drawn smaller when the graphics chip runs late, and
  its size was chosen for how long the game's renderer took a frame, not for
  how often frames really came. At Induction's street, where a frame comes
  about every 30 ms because the game's own threads are busy and the chip
  needs about 23 of them, the scene stayed at 58% of its width. Now the size
  follows the real pace: in the same view it was drawn at 64 to 84% of its
  width for half of the play (a quarter of it at 76%), and the game ran at
  35.6 frames a second against 35.1 to 35.4 before. Where the chip itself
  holds the frames back, as at Atlas's funeral in the hand (48 frames a
  second), nothing changes. With the dock's clocks (set in the hand) the
  street was drawn at its whole size for all of the play, at 36 frames a
  second.
- **A crisper picture where the chip has time to spare.** While the 3D scene
  is drawn smaller it is now sharpened before it is stretched to the
  screen, only where the graphics chip has time left over, so it costs no
  frames: walls and the ground look crisper in Induction's street (35.8
  frames a second against 35.6 without). Where the chip is the limit, as at
  Atlas's funeral, it stays off; sharpened there anyway it cost 3.5%. The
  interface is never sharpened. `MW2_SCENE_SHARPEN=0` in `sdmc:/aw-nx/.env`
  turns it off (40 is the default, up to 100 for more).
- **A little faster where the graphics chip is the limit.** The game's own
  colour correction, applied to every frame on its way to the screen, now
  takes 1.3 ms of the chip instead of 2.2 at Atlas's funeral: play there ran
  at 48.7 frames a second against 48.1, with the same picture.
- **Cutscenes on a television get the same time as in the hand.** Docked,
  a cutscene the game draws itself now has a thirtieth of a second a frame
  for its picture, as it has in the hand, so it can be drawn larger at the
  dock's own clocks. Not tried in a dock yet.
- **Anisotropic filtering works in Advanced Warfare.** `MW2_ANISOTROPY=16`
  (2, 4 or 8 too) in `sdmc:/aw-nx/.env`, the PC launcher's ANISOTROPY, did
  nothing in this game: it was set where Modern Warfare 2 and 3 make the
  setting, and Advanced Warfare makes it another way. Now it is set there, in
  the campaign and both multiplayer programs: ground and walls seen at an
  angle keep their detail further away. On the console at its own clocks 16
  costs about 3% at Atlas's funeral (46.6 frames a second against 48.1) and
  more in the open: on Retreat in the disc's multiplayer 35.9 against 42.2
  (two matches with bots, one each). Without the line nothing changes.

The entries below are the detail behind these, newest first.

- **The scene's size follows the frames' own pace on the Switch (December
  2026).** `MW2_SCENE_DYNAMIC` gave a frame of play the display's period, or
  the renderer's own thread's time where that was longer (NxDockMP: docked,
  the street's chip took 18.9 ms of a 25 ms frame and the scene stayed at
  58%). `runtime/scene_pace.h` gives it the frames' own period, the median of
  the last five windows: the period from frame to frame where the chip held
  none of them up, or that period less the renderer's wait for the chip
  where it did (a wait over a thirtieth of the period, or the chip at work
  nineteen twentieths of it), at least the display's period and at most
  50 ms. The step above is judged with 30% of a frame's chip time growing
  with the pixels, from the console with the scene at 58% and 100% in turn
  (`MW2_SCENE_SHARE=58,240`): 22.6 and 30.1 ms at the street's garage mouth
  (17%), 20.8 and 36.0 ms in Atlas's play after the funeral (37%); the step
  is taken where it fits in 85% of what a frame is given, and one that comes
  down again within twelve windows doubles the calm the next waits for, up
  to sixteen times (`renderer_scene.cpp`; `MW2_SCENE_PIXELS`,
  `MW2_SCENE_ROOM` try others in a diagnostics build, which also logs each
  step with its window). `tests/scene_pace_test.cpp` feeds the console's
  windows to the rule. On the console in the hand at its own clocks: the
  street's garage mouth at 58% for 50% of 144 s of play, 64% 11%, 70% 7%,
  76% 26%, 84% 6%, 35.6 frames a second in play (one launch, `p4_s1`);
  Atlas's play at 58% throughout, 48.1 frames a second, as before.

  Docked, an in-engine cutscene that counts for the load boost is a sharper
  cutscene without any clock raised (`loadboost::SharpScene`): a frame is
  given two refreshes at the dock's own clocks (`tests/load_boost_test.cpp`,
  `ASharperCutsceneDockedAndAway`).

  The copy through the display's colour table (`MW2_CHIP_CUTS=table`) reads
  the table as a sampled image, through the texture cache, where its three
  reads a pixel went to a storage image (`display_table.cpp`): at Atlas's
  funeral 1.33 ms of the chip a frame against 2.19, Atlas's play 48.7 frames
  a second against 48.1, the picture the same. Tried and left out: the same
  copy as a compute pass with the table in the group's shared memory took
  6.54 ms a frame at the street against 1.50 (NVK on the GM20B).

  The scene's part is sharpened before its stretch (`MW2_SCENE_SHARPEN`, 40
  in the Switch's campaign; `shaders/scene_sharpen.comp`, a clamped unsharp
  mask, a compute pass so the renderer's bound descriptor sets stay as they
  are: a graphics pass of its own lost the interface's textures on the PC)
  only where the chip has room (`State::Scene::sharpenRoom`, from the
  scene's windows): 0.45 ms a frame at 594x348; the street 35.8 frames a
  second with it against 35.6; Atlas's play, chip-bound, went without it in
  7,315 of 8,911 stretches. `MW2_SCENE_TEXTURE_LOD=<percent>` samples the
  scene's textures nearer the whole scene's mip while it is drawn smaller
  (off by default: 0.12 ms at 50, 0.25 at 100).

  Tried and left out: reading the profile book (`profiles.txt`) before the
  title's threads start, so its first read is not under the sign-in lock
  XAudio2's thread asks for as the sound starts (NxDockMP's finding). The
  wait went, but audout then ran dry 3 to 12 times a launch instead of once
  (nine launches against five): that stall had been giving audout's queue a
  head start, and without it the mixer ran at the queue's floor for the
  rest of the run (0 frames dropped and 716 to 6,404 early pumps a launch,
  against 7 to 34 dropped and at most 2). The same build without it: 8
  dropped, 2 early pumps, one dry at 16 s (Atlas). The one underrun as the
  sound starts, about 20 s before the first film, stays; a fix belongs in
  the sink (a fuller start), not the sign-in.

- **A film's close no longer holds up the sound (December 2026).**
  `kernel::CloseHandle` (`runtime/kernel/objects.cpp`) let the closed object
  go with the handle table's lock held. A file's going is its `fclose`, a
  request the SD card answers after whatever else it serves: 60 to 130 ms on
  the console as a film ended while the level's shaders and textures were
  read (the Cinematic thread closing the title card's film at 112 s of
  Induction from the start, the main thread as the start screen's film gave
  way to the loading film at 58 s). Every thread that looked a handle up
  meanwhile slept for the lock -- the title's XAudio2 thread releasing a
  semaphore, the main thread setting an event, the film's thread releasing a
  mutant, the XAM notification thread -- and the mixer's callback waits for
  XAudio2's thread: callbacks of 52 to 196 ms, audout dry, at those moments in
  every launch. The handle is now taken out under the lock
  and the object let go after it, still before the close returns
  (`tests/kernel_objects_test.cpp`: another thread's lookup is answered while
  a closed object's going takes its time); a save file's flush at its close
  no longer holds the lock either. `MW2_MIXER_TRACE` showed it: it now also
  takes every registered thread at 24 and 72 ms of a long callback, where it
  is and the title's wait it is in (`runtime/switch/mixer_trace.cpp`,
  `crash_switch.cpp`, `kernel/sync_objects.cpp`).

  On the console at its own clocks, Induction from the start, 300 s: the
  callbacks of 20 ms or more 3 -> 1 with the trace on, the longest
  102.5-196.3 -> 55.4 ms, frames mixed late 50-66 -> 15 (49-53 -> 40 with it
  off); audout dry 3 or 4 times a launch -> once (four launches before, two
  after), the one left at 16 s as the game starts up, at none of the seven
  film closes. That one is another lock: the sign-in's first read of
  `profiles.txt` holds the sign-in's lock, which XAudio2's thread asks for in
  the same second. Seven more launches of the build (Atlas, the street, the
  dock's clocks): audout ran dry within a second of a film's close once, at
  the dock's clocks without the boosts, in a launch whose longest callback
  was 13 ms (the mixer ran late there, nothing held it), and the traced
  launch at the street had no callback of 20 ms or more.

- **`MW2_ANISOTROPY` in Advanced Warfare (December 2026).** Its hook was
  `Dvar_RegisterInt`'s, through which Modern Warfare 2 and 3 register
  `r_texFilterAnisoMin`; Advanced Warfare has no such routine. Its
  R_RegisterDvars (`sub_825A3C08`) registers the setting, 1 by default and 1
  to 16, through a wrapper (`sub_8249FAE8`) of the one routine every dvar goes
  through, and its sampler states (`sub_825D6E78`) take each material's 1:1,
  2:1 or 4:1 as at least `r_texFilterAnisoMin` and at most
  `r_texFilterAnisoMax` (16). `runtime/dvar_register.cpp` (new) hooks that
  routine once (`T_Dvar_Register`: the campaign's, the disc multiplayer's
  `823846C8`, title update 17's `82366E48`): `anisotropy::Registering` puts
  the asked value in the default's word of r6 when the name is
  `r_texFilterAnisoMin`, the type an integer and the value inside the range
  in r8 (`anisotropy::AsDefault`), and the load boost's two campaign dvars are
  kept after it as before (`loadboost::Registered`, the campaign only). On the
  console at its own clocks, a launch an arm (9 Dec 2026), Atlas's funeral:
  in play 48.1 -> 46.6 frames a second (the chip 20.8 -> 21.5 ms a frame, the
  scene at 58% of its width), its cutscene 60.0 -> 58.8 (15.5 -> 16.3 ms, the
  scene whole); the grave's carpet and the soil keep their grain at an angle
  in the same looks; the log says `anisotropy: r_texFilterAnisoMin registered
  with 16` each time the renderer registers its dvars, in all three programs.
  The disc multiplayer on Retreat, two minutes of a match with six bots each:
  42.2 -> 35.9 frames a second, 0 -> 39 seconds under 30.
  (`runtime/texture_filtering.cpp`, `texture_filtering.h`, `load_boost.cpp`,
  `load_boost.h`, `title.h`, `tests/anisotropy_test.cpp`)

- **The film boost covers the whole loading screen, and a pause over a film
  that plays over the level (December 2026).** The graphics chip and the
  memory were raised while the loading screen's film played; they are now
  raised from the moment the level starts loading until play begins, film or
  not (`clocks: raised for the loading screen (film raise 2)`). A film over
  the level was held 40 s at most; a box that held the level over Atlas's
  minute-long opening film (the save-device box on a console that has none
  chosen, or the pause menu) used those 40 s up, the last 19 s of the film
  had nothing raised, and the mixer was late into the funeral. Such a film now
  stands still with the pause: 3 s into it the clocks are given back, they go
  up again when the box goes, and only the time without a pause counts
  towards a cap of 60 s. On the console: Induction from the start loaded in
  22.8 s (23.0 before), the mixer never late, 49 frames mixed late in the
  launch (77 before), audout dry 3 times (4 before); Atlas's opening and
  funeral raised from the box's end to the funeral's end (45 s), 59.6 frames
  a second there against 52.3, the mixer on time through both.

- **Tried and not kept on the Switch: FSR 1's EASU for the scene's stretch,
  and sharpening by default.** EASU in place of the linear stretch from the
  street's 594x348 to 1280x720 took 6.13 ms of the chip a frame at the
  console's own clock, against 0.49 ms. RCAS on the way to the window
  (`MW2_SHARPEN=50`, still there to choose) crisped the funeral's edges and
  their stair steps for 47.9 -> 45.4 frames a second (docs/rendering.md).

- **Vertex programs in the form made for their draw (`MW2_LEAN_VS=1`, on by
  default in the Switch's campaign; `horizon::ApplyDefaults`).** A draw's
  vertex program is translated once more in a form (`shader::form`, a bit
  field kept with the module and in the pipeline key's `forms`) that writes
  only the interpolators its pixel shader reads, the record's place only for
  a pixel shader that takes it (a depth-only draw is paired with the pixel
  module that takes no record), a point size only for points, and no window
  transform where the viewport's is on. The module that fits everything
  wrote sixteen interpolators, the record and a point size from every vertex
  of every draw: on the console a depth-only vertex cost 10.3 ns an index
  with them and 2.2 without. A form is one more pipeline library, built by
  the shader workers at the first draw that asks; its pipeline is never
  fast-linked (`FormPipeline`): the draw keeps the modules that fit
  everything until the optimiser's link of the form's pipeline is in.

  On the console a fast link draws no colour until its optimised link
  replaces it: NVK compiles a fragment shader library before the link gives
  it its colour formats, and the dead-colour pass of
  `switch/patches/mesa-mw2nx.patch` takes that for no colour attachment and
  removes every colour write (the console's own statistics: of 2,700
  pipelines of Atlas linked both ways the vertex shader the same in every
  one, the pixel shader a median 42 instructions fast against 549
  optimised). The forms' work went first, so in Induction's drop pod about
  130 of the title's pipelines stayed fast-linked 20 s longer than without
  forms, over the whole of the crew's close-up: the crew dark and
  untextured (NxGhostHome, 8 Dec). Now the work is ordered
  (`runtime/gpu/vulkan/job_order.h`, new): the shader workers take a shader a
  draw waits for first, a form after those and before the load's, and a
  form only while no fast link waits for its optimised link (the optimiser
  runs on the CPU time nothing else wants, which compiling forms took); the
  optimiser takes every fast link's optimised link before any form's. The
  end of a run says how long fast links were drawn with. Keeping the colour
  writes in the driver instead was tried: fast links drew right, but every
  fragment library's key in the pipeline cache changed and the first start
  with the owner's cache took 330 s to the menu instead of 21, so the patch
  is left as it is.

  On the console at its own clocks, a launch an arm (8 Dec 2026): Induction
  from its start, the drop pod's crew close-up the same as without forms
  look for look; the checkpoint frame under its dialog 22.0 against 26.0
  frames a second, the chip 46.6 against 39.3 ms; the fast links drawn
  322 ms on average and 3.1 s at the most, against 338 ms and 2.3 s without
  forms. Atlas's funeral, the same 95 seconds: 46.2 against 49.9 frames a
  second, the chip 21.6 against 19.1 ms, the canopy over the grave the same
  in every look from 220 s on.
  The title card's letters turning into others as it fades is the title's
  own: the launch without forms shows it too. `MW2_TIME_DRAWS` and
  `MW2_TIME_STATS` (new) split the pass timer's table by draws and add the
  chip's own counts; `MW2_SHADER_STATS` and `MW2_SHADER_IR` say each form's
  figures. (`runtime/switch/system_switch.cpp`,
  `runtime/gpu/vulkan/shader_translator.cpp`, `shader_translator.h`,
  `shader_build.cpp`, `renderer_draw.cpp`, `renderer_libraries.cpp`,
  `job_order.h`, `renderer_pipelines.cpp`, `renderer_passtime.cpp`,
  `renderer_playturn.cpp`, `pipeline.cpp`, `tests/shader_forms_test.cpp`,
  `tests/job_order_test.cpp`)

- **The HOME menu gives back what the boosts hold before the system suspends
  the game (`runtime/switch/home_watch.h`, new).** libnx starts an
  application under `SuspendHomeSleep`, which has the system suspend it the
  moment the HOME menu is up and tell it nothing, so a give-back there never
  ran: on the console a launch holding the GPU at 921.6 and the memory at
  1600 MHz logged them so 0.8 s before HOME, and its next line came 32 s
  later, back in the game, the memory still at 1600 and the give-back half a
  second after that, for `play stopped` (NxPlayDeep3, 8 Dec). Now, while the
  load boost runs, the game asks for `NoSuspend` (the system tells it the
  focus went to the background and lets it run), and a thread of its own
  reads the applet's messages in the presenter's place (`WatchHome`; a
  present the HOME menu holds up does not hold them up): on `Background` it
  marks the game not in front, polls the boosts' rules under the clocks'
  lock -- the CPU's hold and the two clocks' are now given back at once
  with the game not in front, whatever the quiet and the two seconds say --
  reads the clocks until what was given back has left the boost's rate
  (hoc-clk's next tick, a second at most), logs `clocks: behind the HOME
  menu: CPU ..., GPU ..., memory ... MHz, read N ms after the give-back`,
  and then asks for `SuspendHomeSleep`, under which the system suspends a
  game behind the HOME menu at once. The system's `InFocus` while it waits
  is not believed (under `SuspendHomeSleep` it says so of a game behind the
  HOME menu) until the game has been suspended and runs again -- 250 ms gone
  between two of its looks 50 ms apart, or the system's count of the time
  suspended (`appletGetProgramTotalActiveTime`) -- or 5 s have passed; then
  it asks for `NoSuspend` again and reads the focus afresh
  (`focus: in front again, N s after the HOME menu`). A library applet in
  front (`OutOfFocus`) is in front as before. `tests/home_watch_test.cpp`
  (new, `home-watch`) runs the rules against a model of the applet manager
  (yuzu's reverse-engineered `lifecycle_manager.cpp`), with hoc-clk's tick at
  four phases, a suspension 30 ms late, `Background` said under
  `SuspendHomeSleep`, no count of the time suspended, a moment's run behind
  the HOME menu and a system that never suspends: the clocks read back at
  their own before every suspension, never in front behind the HOME menu,
  in front within 0.1 s of the return; `load-boost` checks both holds given
  back in the next pass. Ten copies with one rule taken out each fail them.
  On the console (8 Dec, NxGhostHome's launch `gh_p1`), HOME in the drop
  pod's cutscene with the CPU at 1785, the GPU at 921.6 and the memory at
  1600 MHz: both holds given back and `behind the HOME menu: CPU 1020.0, GPU
  307.2, memory 1331.2 MHz, read 51 ms after the give-back` were the game's
  last clock lines before 15.8 s with no line at all; then `in front again,
  16.0 s after the HOME menu`, and the cutscene's raise again 0.9 s after.
  (`runtime/load_boost.h`, `runtime/switch/system_switch.cpp`,
  `runtime/switch/horizon.h`, `tests/load_boost_test.cpp`,
  `tests/CMakeLists.txt`)

- **Performance mode (`MW2_PERFORMANCE`, off by default; the launcher's row
  of that name; the Switch's campaign, in the hand).** Play qualifies after
  thirty consecutive world frames and remains active through brief gaps.
  It ends after three seconds without a world frame, on a level load or
  after a three-second pause (`cl_paused`). The CPU uses the ordinary load
  boost's 1785 MHz hold; the GPU and memory use the film boost's 921.6 and
  1600 MHz hold. Handoffs between loading, cutscenes and play reuse a hold;
  the audio load cushion does not follow the CPU boost into ordinary play.
  `Ended::PlayStopped` and `Ended::Paused` distinguish the give-back.
  Each clock honours its existing Horizon-OC override, including the lag
  as a boost is released. The minimum hold is two seconds, with half a
  second of quiet before an ordinary give-back. Docking during play and
  HOME bypass that delay.
  `loadboost::Begin` takes it beside the film boost and the sharper
  cutscene; it runs only where the load boost does (the console's own
  clocks, `MW2_LOAD_BOOST` not 0). The launcher's Settings have a
  Performance mode row (Off, On) that writes `MW2_PERFORMANCE=1` to `.env`.
  Earlier GPU-only measurements (handheld, charger, ten minutes per run):
  Atlas's funeral 51.2 fps, 1% low 27.0, chip
  12.7 ms, scene 77 % against 44.5 fps, 24.4, 22.4 ms, 58 % at the console's
  own (`MW2_CUTSCENE_SHARP=0` in the control so its play stays at 307.2), the
  SoC peak 48 against 46 °C, the board 49 against 48; Induction's street
  (the renderer's thread sets the pace) at equal draws 26.9 against 27.3
  fps, the SoC 44 against 43 °C. The rule (at most 8 °C over the control,
  never 70) holds at 921.6 MHz, the highest level, so that is the level.
  On the console the system suspends the game the moment the HOME menu is
  up; the hold is given back before it lets it (the HOME entry above). In
  NxGhostHome's launch `gh_h1` (Induction's street, 8 Dec) the power line
  before HOME had the GPU at 921.6 and the memory at 1600 MHz; `given back,
  the game is not in front` and `behind the HOME menu: CPU 1020.0, GPU
  307.2, memory 1331.2 MHz, read 303 ms after the give-back` were the last
  lines before 20.4 s with none, then `in front again, 20.8 s after the HOME
  menu` and `raised for performance mode` 1.2 s after that.
  (`runtime/load_boost.h`, `runtime/load_boost.cpp`,
  `runtime/switch/system_switch.cpp`, `switch/launcher/main.cpp`,
  `tests/load_boost_test.cpp`, `README.md`, `docs/switches.md`)

- **The sharper cutscene (`MW2_CUTSCENE_SHARP`, on by default; the Switch's
  campaign, in the hand).** While an in-engine cutscene counts for the load
  boost (`ammoCounterHide` over a world that is drawn, its 240 s cap, a pause
  of 3 s taking it away until the pause is over), the graphics chip and the
  memory are raised to the film boost's 921.6 and 1600 MHz by the film
  boost's own hold (`loadboost::Machine`: one hold for a movie and for a
  cutscene, `Decision::filmReason`, the give-back's words for either), so
  with its rules: an override of the player's in Horizon-OC is left a clock
  at a time, hoc-clk's lag after a give-back is not taken for the player's,
  two seconds at least, half a second of nothing before the give-back,
  docked at once, HOME in front. `horizon::FilmBoost` now returns the clocks
  it took. The renderer follows `loadboost::SharpScene()` (the hold is for a
  cutscene and the GPU itself is among the clocks taken: the memory alone
  grows no scene): a frame is given two refreshes of the display (33.3 ms)
  instead of one, the share jumps as far as the stepper's careful estimate
  allows (`adaptive::SharpLevel`, half of a frame its pixels) after two
  windows of ten frames with room, a step that had to come down again makes
  the next one up wait the usual second and a half, the shadows are left to
  play, and when the cutscene stops counting the scene goes straight back to
  its share, half a second before the clocks. On the console (Induction from
  its start, the opening and the drop pod to its checkpoint dialog, two
  launches an arm in the order B A A B, `MW2_CUTSCENE_SHARP=0` against 1,
  handheld on the charger): the pod's 61 s ran at 52.1 and 52.6 frames a
  second against 38.1 and 38.1, the chip 17.0 and 16.8 ms a frame at 921.6
  MHz against 26.6 and 26.5 at 307.2, the scene at 100% for 54 and 55 of the
  61 s and at 92% for 6 (the drop through the clouds) against 58% for all of
  them; the crew's close-up 57.0 and 57.4 against 42.9 and 42.5, the whole
  scene throughout; the vest's crop in the looks has 2.4 times the variance
  of its Laplacian (72 and 64 against 29 and 27). The SoC peaked at 48 and
  48 °C against 45 and 46, the board at 50 and 50 against 48 and 49. The two
  clocks were raised 17 to 22 ms after the CPU's raise for the cutscene and
  given back 0.5 s after the scene went back, `the game is paused`, 3.5 s
  into the pod's checkpoint dialog; hoc-clk had them at 307.2 and 1331.2 MHz
  2 s later. Under that dialog (both arms at the console's own clocks and
  58%) the frame took 46.3 and 47.1 ms against 44.0 and 44.4: the view the
  dialog freezes is not the same one (more of the cloud in front of the pod
  after the faster drop, the same in both launches of an arm, the same draws
  and indices). The log says `clocks: raised for a sharper cutscene (film
  raise N)`, `renderer: a sharper cutscene: ...`, `renderer: the sharper
  cutscene is over at 100% of the scene's width: 58% again` and at exit
  `renderer: in sharper cutscenes it was drawn at ...` (100% in 92.3 and
  92.6% of their frames). Docked and the multiplayer programs (which have no
  word for a cutscene) are unchanged.
  (`runtime/load_boost.h`, `runtime/load_boost.cpp`,
  `runtime/switch/system_switch.cpp`, `runtime/switch/horizon.h`,
  `runtime/gpu/vulkan/renderer_scene.cpp`, `renderer_state.h`,
  `runtime/adaptive.h`, `tests/load_boost_test.cpp`, `tests/adaptive_test.cpp`)

- **The campaign has the graphics chip's three levers on by default
  (`MW2_VIEW_CULL=1`, `MW2_POST_SCENE=1`, `MW2_CHIP_CUTS=all`;
  `horizon::ApplyDefaults`, campaign only).** `MW2_PLAY_TURN=<world frames>`
  (new, `renderer_playturn.cpp`) has them take turns inside one launch
  (`MW2_PLAY_ARMS`, `base,cull,table+depth,post,all` unless said), each report
  second naming its arm, so they are compared on the same frames. On the
  console at 307.2 MHz, the frame Induction's first checkpoint holds under
  its dialog (1,206 draws), two launches: chip 57.8 / 57.5 ms a frame as
  before, the cull 49.15 / 48.8, the post effects at the scene's size 54.1 /
  53.8, the colour table in one pass and the depth clear cut 56.9 / 56.6, all
  three 44.6 / 44.15 (18 to 23 fps); the renderer's thread 18.9 to 20.0 ms in
  every arm. Atlas's funeral in play: 30.2 ms and 33.7 fps as before, 25.0 ms
  and 39.9 fps with all three (the cull 29.6, the post effects 26.7, the cuts
  29.3). At the street below the owner's Induction checkpoint, where the
  renderer's thread sets the pace (31 fps), the frame's time is the same in
  every arm within 1 ms; the cull's asking costs that thread 1.6 to 3.6 ms a
  frame there and saves the chip about 1 ms, all three save the chip about
  4 ms. The cull turned at that street, 12 still steps of about 50 degrees
  with six looks each and a slow pan, the arms taking turns every 120 world
  frames: nothing missing or late at the view's edges in any look; what the
  looks of one view differ by is the level's flickering lights, its smoke and
  the gun's sway, in every arm alike. With the post effects at the scene's
  size the picture is the same, the scene sits half a pixel to a pixel higher
  and to the left under the interface, and a little crisper.

- **The second mission's loading film no longer breaks up: no thread waits
  for the SD card to write a line of the log (`MW2_LOG_QUEUE`, on).** The
  audio mixer's callbacks of 50 to 515 ms in Atlas's loading film were not
  ready and not run, as the line said: `MW2_MIXER_TRACE=1` (diagnostics),
  which times every host step inside the callback and pauses the mixer every
  2 ms to see where it sits, found 77 of its 79 callbacks of 20 ms or more
  (12.9 s of the 13.0) in one step, a log line -- the movie trace's line for
  every sixteenth frame, written from inside the callback -- asleep in
  `svcArbitrateLock` for stderr's lock (`mutexLock` < `rmutexLock` <
  `_vfprintf_r` < `mw2log::Write`), in 3788 of 3857 samples held by the log's
  own writer, which sat in the file system's `fsdev_write` under `fflush`: the
  log's lines gathered in 64 KB of stdio's buffer, written to the card twice a
  second with stderr's lock held, and a write of 2 to 19 KB took 200 to 600 ms
  while the level loaded. Every thread that logged a line meanwhile waited
  that long: the film's own thread (its steps), the level's loader (its slow
  reads). Now stderr is a device whose write copies the line
  into 1 MB of memory (`runtime/log_queue.h`) and returns, and a thread of the
  log's writes it to the card through a file of its own; a line that finds the
  memory full is left out and counted in its place, and at a fault and on
  every way out the rest goes to the card at once (`horizon::LogDirect`).
  `MW2_LOG_QUEUE=0` is the old way. On the console, Atlas from its load with
  the measuring keys (`MW2_LOG_ALL`, `MW2_MIXER_LOG`, `MW2_TRACE_MOVIES`), two
  launches an arm (one of each traced): the loading film broke 0.02 and 0.02
  times a second against 2.01 and 2.15 the old way, its mixer frames late 0
  and 42 against 1,085 and 1,011, the film stepped 29.3 and 29.2 frames a
  second with 0 and 1 stalls against 23.3 and 22.0 with 65 and 69, the load
  took 61.8 and 65.9 s against 68.9 and 79.3, SoC and board at most 46 and
  48 C in both; the traced launch had no callback of 20 ms or more, against
  79. The `cores:` line no longer calls such time "ready and not run".
  (`runtime/switch/log_switch.cpp`, `runtime/log_queue.h`,
  `runtime/switch/mixer_trace.cpp`, `runtime/main.cpp`,
  `runtime/switch/crash_switch.cpp`, `tests/log_queue_test.cpp`,
  `docs/switches.md`.)

- **The second mission's loading film: where its breaks come from, and two
  switches (off).** Atlas's loading film (`recovery_load.bik`, read out of the
  install disc's package on the SD card) broke up 2.1-2.3 times a second with
  the film boost and 6.7-7.6 without. It is not the processor: with
  `MW2_CORE_TRACE=1` the four cores were 43, 41, 27 and 53 % busy through the
  load (the system's share of the fourth among them), no core was ever over
  90 % in a second, and the game's threads together used 1.2 cores; Bink's
  two decoders took 23 % of a core each at 13.5 ms a frame, as in Induction.
  The level's load waits for the card (its loader, `Database`, reads 256 KB
  at a time, one at a time, 2.9 MB a second), and the film stood still 55 to
  80 times for 0.1 to 1 s: where its own 128 KB reads waited 100 to 180 ms
  behind the level's, and where the audio mixer's callback, ready to run on
  the first two cores, did not run for 50 to 515 ms (not on a core, not
  waiting for the title's objects, its spin locks or its delays).
  `MW2_FILM_READAHEAD=<MB>` reads a film with sound ahead of the title on a
  thread of its own, 512 KB at a time, that many megabytes ahead: on the
  console (one launch, 8 MB) 268 of the film's 273 reads came from memory,
  the film stood still 55 times instead of 70-80 and its load took 64.7 s
  against 72.5-79.5 with the boost, but the breaks stayed at 2.3 a second, so
  it stays off. `MW2_CORE_TRACE=1` (diagnostics) writes a `cores:` line a
  second: each core's busy share, the game's threads' shares, cores,
  priorities, masks and file reads, the card's reads and the film's steps; and
  a mixer callback over 20 ms with where its time went.
  (`runtime/film_ahead.h`, `runtime/kernel/files.cpp`,
  `runtime/switch/core_trace.cpp`, `tests/film_ahead_test.cpp`,
  `docs/switches.md`.)

- **The sound of the first loading screen and the mission's title card no
  longer breaks off: while a movie with sound plays in the hand, the graphics
  chip and the memory are raised too.** The game shows a movie one frame for
  every two frames it draws, and Bink hands the movie's sound over with its
  frames. At the console's own graphics clock (307.2 MHz in the hand)
  Induction's loading screen draws 52 frames a second and its title card 30,
  so the films played at 25 and 15 frames a second instead of 30 and their
  sound broke off 6 and 12 to 13 times a second. Now, where the load boost
  runs, the film boost raises the GPU to 921.6 MHz and the memory to 1600 MHz
  (Nintendo's highest, `MW2_CLOCKS=max`'s) for as long as such a movie counts
  for the load boost, and gives them back half a second after it ends: on the
  console (two launches against two) the loading screen then drew 60 frames a
  second, the films played at 28, and the breaks fell to 0.04-0.27 a second on
  the loading screen and 0.08-0.15 on the title card; the chip peaked at 45-46
  C against 42-44, the board at 47-48 against 45-47. The in-engine drop pod,
  where no film with sound plays, and play itself are not raised for. Docked, the
  console's own rates (768 and 1600 MHz) are left as they are, and docking
  during a movie gives them back at once. An override the player holds in
  Horizon-OC is left as it is, for each clock on its own, as the CPU's is
  (the load boost's rule for `hoc-clk`'s lag now covers all three clocks).
  `MW2_FILM_BOOST=0` turns it off. `MW2_FILM_PACE=1`, a test, begins the
  title's frames with one frame fewer in flight while a movie plays, which
  was to let a movie step at every frame: on the console it changed nothing.
  A film raised for again before `hoc-clk` has put the last give-back in
  place (two films back to back, 47 ms apart on the console) now says the
  console's own rate in its `clocks:` line and in its give-back's, where it
  said the boost's own (`the GPU 921.6 -> 921.6`, then `the GPU's own
  921.6`); the clocks themselves came back as they should.
  (`runtime/load_boost.h`, `runtime/switch/system_switch.cpp`,
  `runtime/film_pace.cpp`, `tests/load_boost_test.cpp`.)

- **The load boost no longer leaves a level's load at the console's own
  clocks when the load follows the menu at once.** On the console the boost
  gave the CPU back as the start-up ended at the title's first menu, the
  level's load began 70 ms later, and Horizon-OC's `hoc-clk`, which takes an
  override at its next tick, still showed the boost's own 1785 MHz: the boost
  took that for an override of the player's, left it alone, and the whole
  load ran at 1020 MHz (37.4 s instead of 26.9). Now the player's override is
  the one `hoc-clk` held before the boost raised anything, or one he has set
  since; the boost's own rate shown before its give-back has landed is not
  his. And the start-up's raise is held three seconds at the first menu
  instead of half a second, so a level opened from the menu at once loads at
  the start-up's raise instead of being handed back a moment before it.
  (`runtime/load_boost.h`, `tests/load_boost_test.cpp`: the console's launch
  replayed, and `hoc-clk`'s lag.)

- **The sound while a film plays: the mixer is on time.** On Induction's
  first loading screen and its title card the audio mixer started its frames
  8 to 12 ms late: the title's `GetCurrentThread()` is `(HANDLE)-2`, which the
  runtime did not answer, and with that Bink's sums put its film decoders at
  time critical, the sound's own priority, on the cores the mixer runs on,
  where Horizon lets the first of a priority keep its core. It is now
  answered as the calling thread (`MW2_SELF_HANDLE=0` leaves it as it was):
  in six launches of Induction with the load boost on, 1 to 7 frames of five
  minutes were late and the mixer was never late for long, against 441 to
  462 without it; the load took as long. Two more calls of the campaign's
  name their own thread this way and now take effect (`docs/switches.md`).
  While a film plays, its sound still has short silences, 6 a second on the
  loading screen and 10 on the title card: they are not in the films (their
  sound tracks have none) and not the threads' priorities
  (`MW2_BINK_PRIORITY=1`, a test, puts the film's sound and file threads
  above everything but the sound and leaves them as they are). The title
  steps a film one frame for every two frames it draws, and Bink hands its
  sound over at the film's pace; at the console's own graphics clock the
  loading screen runs at 52 fps and the title card at 37, so the films play
  at 26 and 18 frames a second instead of 30 and their sound runs short.
  `MW2_MIXER_LOG=1|2` says the mixer's frames, where a late one's time went
  and the gaps in the mix. `MW2_MIXER_PRIORITY` and `MW2_MIXER_CORE` were
  tried and were no better or worse; `MW2_AUDIO_LOAD_CUSHION` and
  `MW2_DISPATCH_INHERIT` are built and not yet tried on the console. The log
  now says each priority a thread asks for, four at most a thread, where it
  said the first 64 asks of a run.

- **The sound on the first loading screen and in cutscenes: the CPU is raised
  while they last, and play stays at the console's own clocks.** At the
  console's own 1020 MHz, which 0.3.1 made the default, the mixer finished its
  frames late over the campaign's first load: from 61 to 142 s of a launch of
  Induction (the loading screen and the opening's first 38 s), in 0.3.0 and
  0.3.1 alike at those clocks, and the sound broke up. 0.3.0 had run that load
  at 1963.5 MHz. Now, while the game starts up (until its first menu), loads a
  level (from the level's loading screen until play begins), plays a movie
  with sound (a logo, a briefing, a cutscene, the mission's title card) or, in
  the campaign, shows a cutscene that the engine draws itself (Induction's
  drop pod, where the mixer was late too: the game's own word for a scripted
  scene, its `ammoCounterHide`, for as long as it is set over a world that is
  drawn, four minutes at most), the CPU alone is
  raised to 1785 MHz, Nintendo's highest rate, through the code **Clocks:
  Nintendo's highest** uses; it is never the graphics chip or the memory,
  never Horizon-OC's overclock, and a CPU override you set in its overlay is
  left as it is. It is held two seconds at least, and the console's own comes
  back half a second after the loading screen, the movie or the cutscene is
  over; in play
  the CPU stays at 1020 MHz. A pause over a cutscene (the pause menu, or a
  box of the game's that holds the level, such as the save-device box after
  the drop pod, which held the raise for 111 s on the console) gives the CPU
  back once it has lasted 3 s, by the game's own `cl_paused`, and the
  cutscene is raised for again when the pause ends, under the same four
  minutes from when it began. On the console (Induction with the player's
  own keys, the pause menu held 30 s over the drop pod): the CPU was given
  back 3.5 s into the pause, `power:` read 1020 MHz through it and 1785 MHz
  again from the second the pod went on, and the save-device box after the
  pod gave it back 3.5 s after it came up. What a player may notice: a warmer
  console while they last (the chip at most 45 to 47 C against 43), and the
  sound whole where it broke up: on the console, Induction with the player's
  own keys, the mixer was late for 0 s of the launch against 119 s with 0.3.1,
  1 frame late against 1,220, and the load took 22.7 s against 38.2. The log
  has a line each way (`clocks: raised for the loading screen`,
  `clocks: raised for an in-engine cutscene`, `clocks: given back, the
  cutscene ended`, `clocks: given back, the game is paused`, `clocks: given
  back, play began`). `MW2_LOAD_BOOST=0` in
  `.env` turns it off; with **Clocks: Nintendo's highest** or **Overclock**
  chosen it does nothing. The multiplayer has no scripted scenes and none is
  looked for there; its loads and films are raised for as the campaign's are,
  which no console has run yet. (`runtime/load_boost.h`,
  `docs/switches.md`.)

## 0.3.1

Steadier: no "Lost connection to host" as the next match loads, no closing at a
match's load, no freeze after many matches, a long evening of maps in one
launch that keeps its memory, a close from the HOME menu in seconds and without
an error message, achievements kept on the SD card, and the game no longer
changes your console's clocks unless you choose it.

**To update**, build the programs again from your discs, as for 0.3.0 (`git
pull` and `switch/setup.sh` on a PC, or your builder's workflow again), and
copy the new files over the old ones on the SD card, the launcher with them.
The fixes are in the programs, not in the launcher: `aw-nx.nro` alone changes
none of them, and the new launcher's **Clocks** setting does what it says only
with the new programs.

- **Advanced Warfare's disc multiplayer: "Lost connection to host" as the next
  match loads, on the console that hosts it.** Back from a match the lobby's
  menu is up before the lobby's own level (the room behind it, a level on a
  server of its own). Start Game in those seconds shut that server down while
  its player was still connecting, the server told the player to go by a
  packet nobody read, and the client read it in the match's load and took it
  for the match's server: the notice, and the menus again. The lobby's level
  is up 8 to 20 seconds after a match on the Switch, and three maps in a row
  with Start Game pressed some seven seconds after the report did it at the
  third every time (3 Dec, eight launches, one of them a build of the commit
  before `switch-evening`). The packet of a lobby that was shut down while it
  loaded is now dropped when it arrives (`runtime/aw_server.cpp`).

- **Xbox LIVE with title update 17 (`awmp17.nro`) ended in "The Call of Duty:
  Advanced Warfare service is not available at this time" about a minute after
  the menu opened** (`EXE_DEMONWARE_DISCONNECT` in the log). The updated
  multiplayer asks for its playlists and settings under other names than the
  disc's (`playlists_tu20.aggr`, `social_tu20.cfg`) and reads another version of
  the playlist file, which counts its recipes and must hold at least one; the
  stand-in for the publisher's servers answered only the disc's
  (`runtime/online/demonware.cpp`, `tests/demonware_test.cpp` built both ways).
  The disc's multiplayer (`awmp.nro`) is unchanged. **To get it**, `git pull`
  and build `awmp17.nro` again (the runtime only: the recompiled code is kept),
  then copy it over the one in `sdmc:/aw-nx/bin/`.

- **Multiplayer on the Switch no longer ends in "The software was closed
  because an error occurred" at a match's load or its after-action report.**
  The graphics chip lost its channel there every few loads (1 in 4 to 5 in
  tests): the texture cache destroyed a texture it had let go, and the chip
  still read the texture's address within a frame -- a page fault, and the run
  ended. A let-go texture now hands its slot to a stand-in at once, its view
  goes once the graphics chip has finished the frame it was let go in, and its
  image and memory once the chip has finished two frames more
  (`runtime/gpu/vulkan/texture_cache.cpp`); 23 loads in a row without the loss.
  A lost channel now logs why, what was at the faulting address and the code
  that mapped and unmapped it (`runtime/switch/nvk_log_switch.cpp`).

- **AW no longer freezes after many matches in one session.** After 8 to 16
  matches the game stopped in the lobby: each match starts a thread of the
  title's whose 8 MB stack has to come from malloc in one piece, and by then
  the heap was in pieces too small for it, with a few hundred MB still free. An
  ended thread's stack is now kept and given to the next one
  (`runtime/switch/platform_switch.cpp`); 20 matches in a row in one session
  without the freeze.

- **The save of the shader list no longer ends the game when memory is
  short.** On 2 Dec the third level of one launch
  (Retreat, Sideshow, then Ascend; six bots, four-minute matches, the
  console's own clocks, a 151 MB pipeline cache) had 116 MB of the heap free
  in no piece over 1 MB, and the ten-second save of the shader list, which is
  put together as one piece of 1.2 MB, threw `std::bad_alloc` on the saver's
  thread: "The software was closed because an error occurred." A save with no
  room now leaves the file as it is, says so in the log and is made again ten
  seconds later (`WriteShaderCache`,
  `runtime/gpu/vulkan/renderer_pipelines.cpp`). That session still ends in its
  third level (3 Dec): with 110 MB free in pieces of 2 MB the graphics
  driver's shader compiler writes through an allocation it was refused. What
  keeps such a session going is `MW2_RELEASE_PREPARED=1`, off by default:
  seven levels in one launch with it, 374 MB free at the least. That is settled
  in this release by the memory itself, below ("An evening of maps in one
  launch"): seven maps in one launch, and thirteen, run with that setting off.

- **When the Switch's memory runs short in a long match, textures are no longer
  black for the rest of the session and the game no longer ends on it.** In a
  ten-minute match (Retreat, six bots, the console's own clocks) the heap, which
  is the game's memory, the graphics driver's and the runtime's at once, went
  from 700 MB free in the menu to 73 MB in no piece over 1 MB: the texture
  cache's 16 MB blocks had grown to 320 MB for 206 MB of textures, six uploads
  were refused memory and their textures stayed black, and a quarter of a
  minute later the read of one more ended the game ("The software was closed
  because an error occurred"). Now a texture the cache lets go hands its memory to the next one
  as soon as the graphics chip has finished with it, textures go to the fullest
  block so the emptiest go back, a texture that found no memory is made again a
  little later, the cache gives memory back when the heap runs short, and the
  frame arena is 384 MB, not 512 (`runtime/gpu/vulkan/texture_cache.cpp`,
  `image_memory.cpp`, `texture_room.h`; [docs/textures.md](docs/textures.md#images-and-samplers)).
  Run on a Switch (2 Dec; Retreat, six bots, the console's own clocks, nine and
  a half minutes of play each time): with these changes the heap was never
  under 198 MB free, its largest piece stayed at 64 MB and no texture was
  refused memory; the build before them, in a match of the same kind, went
  down to 64 MB free in pieces of 8 MB and six textures stayed black. The
  frame rate is what the match draws, with or without them: 40.5 frames a
  second at 775 draws a frame with, 42.6 at 669 without, and 38 to 39 in the
  lobby for both. Made to run short on purpose (a larger arena), the cache
  gave the driver's freed memory back first, then let go of what had not been
  drawn lately, and no texture was refused (`tests/image_memory_test.cpp`,
  `tests/texture_room_test.cpp`).

- **An evening of maps in one launch no longer runs the Switch's memory into
  pieces.** Seven maps into one launch 400 MB of the heap were free in no piece
  over 2 MB, and 99 texture uploads found no room (3 Dec). A census of the heap
  (`MW2_HEAP_CENSUS=1`) showed why: every shader the title hands over was 70 KB
  of SPIR-V, ours and the driver's copy in the module, with the driver's cache
  entries for it allocated between; the 3,946 the menu's zones hand over and no
  level draws with were let go of at the first load and left 254 MB free in
  45,960 pieces of 0.4 MB at most. Two changes. The SPIR-V goes once the
  module is made, and on the Switch the module once the shader's library is
  compiled (`shader_build.cpp`): a shader waiting for a draw is 8 KB, not 70.
  Pieces of 1 MB or more -- the driver's device memory, stacks, the guest's
  chunks -- come from a zone of their own at the heap's end, in whole 64 KB
  granules, so nothing small can stand between them
  (`runtime/switch/heap_zone.h`, `heap_switch.cpp`; `MW2_HEAP_ZONE=0` is the
  heap as it was). `MW2_RELEASE_PREPARED` stays off: with the shaders at 8 KB
  letting go of the undrawn ones as each level loads buys 61 MB by the seventh
  map (533 MB free at its load against 472) and costs 2.6 times the draws
  skipped while a shader is compiled after all (521,142 against 200,617).
  Five maps from a warm cache, before and after: the
  heap 654 and 941 MB free as the first level loads; the shaders' own 159 to
  258 MB and 74 to 132; 217 to 254 MB of malloc's part free in small pieces
  and 59 to 81; 402 MB or more between malloc's part and the zone throughout,
  a 64 MB piece to be had at every look, no upload refused
  ([runtime.md](docs/runtime.md#the-switchs-heap)). A frame also spends longer
  destroying let-go images when many wait (`room::DestroyMicroseconds`): half a
  millisecond a frame was one image a frame, and 6,500 came to wait.

- **Closing AW from the HOME menu takes a few seconds, not most of the 15 the
  system allows.** The game holds the close to write its caches and its end
  reports, and the system ends the process 15 seconds after it asked. On
  2 Dec eleven closes after a match took 7.6 to 14.0 s, and one ran over: no
  end reports, no exit.txt, and the HOME menu's "The software was closed
  because an error occurred." 3.3 to 7.4 s of each went on destroying the
  renderer's objects, the texture cache, the Vulkan device and the instance,
  which the system takes back by itself when a process ends, and that came
  before the reports. A close from the HOME menu now stops the threads that
  draw, writes the shader list and the pipeline cache, prints the end reports,
  writes exit.txt and ends the process with everything else as it stands, and
  the log says what each step took (`closing: N ms after the system asked:
  ...`). The pipeline cache is still written only when it holds more than its
  file, and no longer when the card could not be done in what the system
  leaves (a cache over about 375 MB; `pipeline_cache_rules.h`). Its copy is as
  large as the cache, and after three matches in one session the heap had
  140 MB free in pieces of 32 MB for a cache of 137: with no piece for it the
  frame arena, which nothing uses by then, is given back to the heap first.
  The game's own exit, the PC and Android are as they were; the Switch 2
  already closed at once. `runtime/main.cpp` (`crash::RequestClose`),
  `runtime/gpu/gpu.cpp` (`gpu::StopForClose`). On the console (3 Dec): seventeen
  closes from the HOME menu across the campaign, the multiplayer and the
  updated multiplayer, at the menus, right after a level's load, in matches
  and after seven levels in one launch, took 0.2 to 4.6 s, 2.6 to 4.0 s of it
  the pipeline cache's 144 to 214 MB; none showed the error, and the next
  launch loaded the cache and the shader list whole every time.

- **Closing AW from the HOME menu no longer shows "The software was closed
  because an error occurred."** The game holds the close to write its caches,
  then ended its process without telling the system, which takes that for a
  crash. It now asks the system to close it, with ISelfController's Exit as
  libnx's own exit does for an application (`runtime/switch/system_switch.cpp`).
  Starting the game's programs straight from the album's Homebrew Menu is not
  supported: there is too little memory there, and they stop at their start
  (the launcher refuses the album already).

- **Achievements.** The game's call to say an achievement was earned (`XUserWriteAchievements`) is kept on the SD card in rexglue's form, where [PortZone](https://github.com/JohnUzoka/portzone-nx) lists a port's: `sdmc:/aw-nx/achievements/41560914.toml` (what you have earned), `names.toml` (all the game has, written from its own executable at each start: 50 in the game's eight languages, and 90 in nine with title update 17's own list) and the pictures. A popup (name and gamerscore) is drawn over the top middle of the picture for four seconds, with the console's own fonts. See [docs/achievements.md](docs/achievements.md). Checked on a Switch and on Windows by sending the runtime's message for one (`MW2_CONSOLE="100:achievement 194"`), not yet by playing to one.

- **The game no longer changes the console's clocks unless you choose it.**
  Versions 0.1.0 to 0.3.0 raised them on every console by default -- CPU
  1963.5 / GPU 1075.2 / memory 1600 MHz where Horizon-OC was installed, 1785 /
  921.6 / 1600 elsewhere -- and the README did not say so. Now the default,
  **Settings, Clocks: Console's own**, sets no clock and opens no clock tool's
  service: the CPU stays at 1020 MHz, the graphics chip and memory at the
  console's handheld or docked rates, and sys-clk, Horizon-OC and other clock
  tools keep what they set. **Nintendo's highest** (`MW2_CLOCKS=max`, 1785 /
  921.6 / 1600) and **Overclock** (`MW2_CLOCKS=oc`, 1963.5 / 1075.2 / 1600 with
  Horizon-OC) are choices in the launcher; `MW2_CLOCKS=stock` from 0.3.0 now
  means the console's own. With either choice what was there before comes back
  on every way out, a crash's too (before, a fault ended the process with the
  clocks still raised): Horizon-OC's override as it was before the game's --
  yours from its overlay, or none; before, any override was cleared at exit --
  or the console's own rates for the mode it is in then (before, the start's:
  docked after starting in the hand, the graphics chip went back to its
  handheld rate); a run the system ended first leaves
  `sdmc:/aw-nx/clocks.txt`, and the next start puts back what that run left
  (`runtime/switch/clock_choice.h`, `tests/clock_choice_test.cpp`). The
  Switch 2 build reads and sets no clock, as before. Expect fewer frames at
  the default than the figures in the README, which were taken at Nintendo's
  highest and the overclock.

- **The Switch keeps more of its heap through online matches.** Three
  changes: the background warm-up that compiles every recorded pipeline (31,000
  of them, all maps) took the shared 3.2 GB heap from 800 MB to 90 MB free in
  two minutes, and now stops below `MW2_WARMUP_FLOOR_MB` (1024); the pipeline
  cache is read from its file a piece at a time, about 4 MB of whole objects
  each, where the driver copied the whole 197 MB of the multiplayer's cache and
  held it twice while it loaded (a 105 MB cache loads in 2.8 s); and a
  texture's re-read that finds no memory keeps the picture it had instead of
  ending the match (1 Dec: `std::bad_alloc` 72 s into a match with 96 MB
  free). `runtime/gpu/vulkan/renderer_pipelines.cpp`, `pipeline.cpp`,
  `pipeline_cache_rules.h`, `runtime/gpu/texture.cpp`;
  `tests/pipeline_cache_test.cpp`. The warm-up asks how much of the heap is
  free once for every 64 pipelines it builds and never for one that is there
  already: the question is a walk of every free piece of the heap, and asked
  before each record of a list it held the start at the logo for as long as
  the list is: three minutes for a player's 31,402 records, the multiplayer
  menu after 240 s (4 Dec, before this release was cut). It is there after
  60 s now, where 0.3.0 has it after 70, on the same console with the same
  files; Ascend and Retreat with six bots under that list played with nothing
  refused (`runtime/gpu/vulkan/warmup_floor.h`,
  `tests/warmup_floor_test.cpp`, `tests/warmup_list_test.cpp`).

- **The repository also builds the Nintendo Switch 2's programs** (`aw-nx2`,
  run under kaiHEN: [README-switch2.md](README-switch2.md), pull request #2).
  This release's download is the Switch launcher only.

- **Every NRO has the Advanced Warfare icon in the Homebrew Menu, not libnx's default.** `switch/icon.jpg` (256x256 baseline JPEG, the emblem [PortZone](https://github.com/JohnUzoka/portzone-nx) shows for aw-nx, our own art: [THIRD_PARTY.md](THIRD_PARTY.md)) was never in the repository, so the launcher (`aw-nx.nro`, `aw-nx2.nro`) and the programs (`aw.nro`, `awmp.nro`, `awmp17.nro`) were built with the default icon unless you made one yourself. All of them now take it, on the Switch and the Switch 2 (`switch/cmake/nro_icon.cmake`), and a build without it stops at configure instead of falling back. `switch/build.sh`, `switch/setup.sh` (so the online builder too), `switch/windows/build.ps1` and the release and Switch workflows then take the icon back out of the NRO's asset section and fail unless it is the one meant. `tools/nro_icon.py` writes the JPEG from `switch/icon-source.png` and does that check (`--nro`); `tests/nro_icon_test.py` runs in CI. `-Icon` (build.ps1) still gives the launcher a picture of your own.

Known: opening the Tesla overlay menu (L + D-pad down + right stick click by
default) while the game runs can end on Atmosphère's error screen, 2168-0002
with program 420000000007E51A, which needs the POWER button. Seen once, in a
match (3 Dec): Atmosphère's report names the menu's own process (`ovlloader`,
module Tesla-Menu), a read through a bad pointer as one of its threads ended,
and the game had 684 MB of its heap free four seconds before; the console
already held a report of the same fault at the same address from an earlier
date. Not the game's memory; whether the game running makes it likelier is
not known.

Known: at the console's own clocks, which are the default now, the frame rates
are lower than the README's table, which was taken at Nintendo's highest and
the overclock. Measured on the console (3 and 4 Dec, handheld, the default
Graphics, six bots): 41 multiplayer matches of title update 17 averaged 39
frames a second (31 to 47 a match), Exo Zombies' Outbreak 29 to 37, the
campaign's Seoul about 19 to 20 over five and six minutes and Recovery 35 to 37
over three. **Settings, Clocks** has the other two.

Known: the heap still steps down a level at a time, about 25 to 45 MB of each
level staying in use (thirteen maps in one launch ended with 306 MB free at the
least); more than thirteen maps in one launch have not been tried. And as in
0.3.0, rarely the game closed with a graphics error (about once in three hours
of play in testing): the cause found, a match's load, is fixed, and none came
in about five and a half hours of console play on this version, which does not
show it gone.

## 0.3.0

Smoother: sound without gaps, no freezes where something new comes into view
on a new player's first visit, a frame rate counter, and a little faster
everywhere.

**To update**, build the programs again from your discs, as for 0.2.0 (`git
pull` and `switch/setup.sh` on a PC, or your builder's workflow again), and copy
the new files over the old ones on the SD card.

- **Sound without gaps.** audout is handed each of the title's 5.333 ms frames
  as a buffer of its own and kept a few frames ahead, more for a while after
  the game has been busy, as the Android port's output is; the mixer, the
  XMA decoder's threads and the title's own sound thread run above the rest
  of the game (the title's thread priorities are honoured on the Switch, where
  a thread keeps its core until it waits). The title's sound callback took 3.2
  ms of every 5.333 and the output ran dry 1568 times in six minutes of the
  campaign; now 0.6 ms and a handful of times, and recordings of the campaign
  and a match have no audible gaps.
- **No freezes on a first visit.** A shader the game had not compiled before
  was compiled on the renderer's thread at its first draw: 119 ms each, 516 of
  them in Seoul's first minutes on an empty cache, frames at 1 to 16 a second
  wherever the player turned to something new. Now the shader workers compile
  them, ahead of their other work, while the draws that need them wait a
  moment (61 s of the renderer's time to 0.07 s in that run).
- **Shaders compiled during a level's load.** The game's shaders are handed to
  the workers as the level loads them (6152 in Seoul), as the other ports do;
  they run under the game's threads, so they compile in the time it leaves.
- **Frame rate counter**: the launcher's **Settings, Frame rate counter** shows
  the frames of the last second, the longest of them and a graph of the last
  hundred at the top left.
- **Faster**: texture signing and vertex copies in NEON (the renderer's
  largest costs in a level; signing 37% quicker), the guest's memory on 2 MB
  pages, the log written to the SD card in the background, the job workers'
  `Sleep(0)` spins bounded. The campaign's drop-pod sequence went from 47.3 to
  49.2 fps (OC); multiplayer as in 0.2.0.
- **Listed on PortZone**: the repository describes the port for
  [PortZone](https://github.com/JohnUzoka/portzone-nx) (`portzone.json`).

Known: as in 0.2.0, rarely (about once in three hours of play in testing) the
game closes with a graphics error; start it again.

## 0.2.0

Faster, steadier and closer to the console: the campaign's heaviest scene
tested and Sideshow with 6 bots at 54.6 fps on average (were 49.5 and about
45), the buttons by their letters, rumble on in new profiles, and no more
freezes when the console's network stalls.

**To update**, build the programs again from your discs, the same way as the
first time (`git pull` and `switch/setup.sh` on a PC, or your builder's
workflow again), and copy the new files over the old ones on the SD card. On
the first start after updating, the screen stays black for two to three
minutes while the shaders are made again, once. **A** now confirms; the
launcher's **Settings, Buttons: Xbox positions** brings back the old layout.

- **The Android port's runtime up to aw-recomp 0.1.6** merged: the field of
  view kept through spawns, the pipeline cache's rules, the kernel's hash
  functions and the release announcement for Discord.
- **Multiplayer on Venus**: 57.3 fps on average with 6 bots over 150 s of a
  match (53.2 in the same run before the merge), the graphics chip at 13.7 ms
  a frame (was 15.1).
- A rewritten texture is still read at the end of a segment on the Switch
  (`MW2_TEXTURES_AT_BIND=1` reads it at the bind, as the other ports do): read
  at the bind it costs the campaign opening 0.7 fps.
- **Vertices copied in host byte order** on the Switch, so the vertex shaders
  no longer exchange each dword's bytes: the campaign opening 49.0 to 50.3
  fps, the graphics chip 1.3 ms and the renderer's thread 3.3 ms lighter a
  frame; a match on Venus 57.3 to 58.1 fps, the graphics chip 13.7 to 12.6 ms
  (`MW2_HOST_ORDER=0` keeps the guest order).
- **A vertex shader's float constants as a uniform block** on the Switch, a
  window of the frame arena the GPU reads as a constant bank instead of
  fetching each constant: the campaign opening 50.3 to 52.7 fps, the graphics
  chip 19.5 to 17.0 ms and the renderer's thread 17.4 to 14.9 ms a frame
  (`MW2_VERTEX_UNIFORMS=0` fetches them as before).
- With both, the shaders and the pipelines are made again once on the first
  start after updating, into `cache/pipeline-uniform.vkcache`: a screen that
  stays black for two to three minutes while they are, once. The files of
  the kinds before it (`cache/pipeline.vkcache`, `cache/pipeline-host.vkcache`)
  are deleted then, which frees 60 to 250 MB of the card.
- **Vertex copies held for the frame** on the Switch: a vertex window one
  draw copies serves the frame's later draws for as long as the guest has not
  written its pages, which the Switch's write watch tells for a byte of a
  table. The campaign opening copies 4.9 MB of vertex data a frame instead of
  7.7, 53.2 to 54.9 fps in its play, the renderer's thread 1 ms lighter a
  frame (`MW2_FRAME_VERTICES=0` copies each draw's own).
- **The kernel objects' lock without Horizon's mutex** on the Switch: a
  thread that finds it held looks again a while and then sleeps on its word,
  and an unlock lets whichever thread comes first have it, rather than
  handing it to a waiter that has no core yet. In the campaign opening's play
  the waits that found it held went from 88% to 5%, and 2.5 to 2.9 s a
  second of the threads' time waiting for it to 0.04; 54.8 to 55.3 fps
  rather than 54.1 to 54.3, Venus 54.5 ([runtime.md](docs/runtime.md#objects-and-waits)).
  Setting an event already set no longer wakes its waiters again.
- **The face buttons go by their letters**: the button a prompt names is the
  one with that letter, A to confirm and B to go back, as in the launcher and
  the system's menus. The launcher's **Buttons** setting (`MW2_BUTTONS=positions`)
  keeps the layout before it, the Switch's B where the Xbox's A is.
- **No freeze when the console's network stalls**: a campaign left at its
  title screen stopped for good 278 s in, its main thread waiting on Horizon's
  socket service, which had stalled with every socket on the console. The
  game's threads no longer call that service once their sockets are made: with
  no online service what the game sends itself stays in the process, and the
  relay's and the LAN's datagrams are sent and received by two threads of
  their own, which the game only meets through queues. A stall now costs the
  connection, not the game, and a match's main thread no longer looks at the
  socket itself (Venus with 6 bots on the relay, 54.8 fps over 231 s).
- **Rumble on in a new profile**: the console's own default for a profile's
  controller vibration, which a new profile takes its **Vibration** option
  from, where "not set" had turned it off. A profile made before keeps what it
  has: **Options, Vibration** turns it on.
- **A build directory made before** takes the version from `switch/VERSION`
  again; it had kept 0.1.0 after a `git pull`.

Known: rarely, about once in three hours of play in testing, the game closes
with a graphics error ("the Vulkan device was lost" in the log). Start it
again; reports help.

## 0.1.0 (test release)

The first release for testers.

- **The whole game from one Homebrew Menu entry**: the campaign, the disc's
  multiplayer, multiplayer with title update 17 (the map packs' maps) and Exo
  Zombies, with bots in the matches the console hosts. Start it by holding R
  while starting any game.
- **Online with the Android and PC ports** through the same relay server
  (`mw3.yassin.app` by default), or on the local network.
- **Performance**: 60 fps in the menus, 55 to 57 in a multiplayer match on
  Venus with 6 bots, 55 to 58 in Exo Zombies, about 45 on Sideshow and 49.5 in
  the campaign's heaviest scene (OLED, overclocked, Graphics: Adaptive). At the
  console's stock clocks a match is 56. Shaders and pipelines are cached on the
  SD card after a level's first load.
- **One-command build on a PC**: `switch/setup.sh` installs the tools,
  downloads the prebuilt NVK graphics driver, recompiles your discs'
  executables and puts the SD card's files in `out/sd/`.
- **Build without a PC**: [aw-nx-builder](https://github.com/yassinsolim/aw-nx-builder),
  a template that builds the programs in a private GitHub repository of your
  own, from the files the launcher's **Files for the online builder** writes.
- **Launcher**: Settings for the player name, network and relay server, Xbox
  LIVE sign-in, unlock-all, bots, the multiplayer version, field of view
  (multiplayer and Exo Zombies, 65 to 120), frame rate limit, graphics, clocks
  and the log. **Help and tools**: **Report a problem** (`report.txt` with the
  console's versions, what is on the SD card and the end of the log, and QR
  codes for the issues page and the Discord), **Install from disc images**
  (the `.iso` files on the SD card unpacked in place, resumable) and the
  online builder's files.
- **Optional overclock** through Horizon-OC's `hoc-clk` (CPU 1963.5 / GPU
  1075.2 MHz, about a tenth more frames), and an optional patch that gives
  homebrew the fourth CPU core.
