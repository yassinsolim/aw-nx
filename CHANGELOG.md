# Changelog

aw-nx, Call of Duty: Advanced Warfare on the Nintendo Switch. The Android
port's changes, which this fork shares its runtime with, are in
[docs/CHANGELOG-android.md](docs/CHANGELOG-android.md) and in
[aw-recomp](https://github.com/yassinsolim/aw-recomp/blob/main/CHANGELOG.md).

## Unreleased

The sound of the loading films and of the campaign's cutscenes no longer
breaks up, and the first mission loads in about 23 seconds instead of 38.
For those moments only -- the game starting, a level loading, a film with
sound, a cutscene the game draws itself -- the processor is raised, and in
the hand the graphics chip and the memory while a film plays; the console's
own clocks come back as soon as they are over, and play itself stays at the
console's own clocks, as in 0.3.1.

**To update**, build the three programs again from your discs, as for 0.3.1
(`git pull` and `switch/setup.sh` on a PC, or your builder's workflow again),
and copy them over the old ones in `sdmc:/aw-nx/bin`, and the launcher
(`aw-nx.nro`) over the old one in `sdmc:/switch/aw-nx`: its settings have new
rows (Graphics level, CPU cores, Campaign picture, and Handheld boost under
Clocks), each of which changes nothing until you choose it.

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
- **The clocks go up only while you wait or watch.** The processor is back at
  1020 MHz half a second after the loading screen, the film or the cutscene
  ends. In the hand the graphics chip (921.6 MHz) and the memory (1600 MHz)
  are raised only while a film with sound plays; docked they are never
  raised. A pause menu, or one of the game's boxes that holds the level, over
  a cutscene gives the processor back after 3 seconds and raises it again
  when the cutscene goes on. An override you set in Horizon-OC's overlay is
  left as it is, and with **Clocks: Nintendo's highest**, **Overclock** or
  **Handheld boost** chosen your choice wins and neither boost runs.
- **A little warmer while they last.** The chip peaked at 45 to 47 °C in these
  launches, against 43 °C with 0.3.1. What the raises take of the battery was
  not measured: the console was on its charger.
- **To turn them off**, put `MW2_LOAD_BOOST=0` (both boosts) or
  `MW2_FILM_BOOST=0` (the film's alone) in `sdmc:/aw-nx/.env`.
  `MW2_LOG_QUEUE=0` writes the log the old way.
- **Not yet tried on a console:** the multiplayer programs with these changes
  (they raise the processor the same way while a map loads and while a film
  plays), and docked play.

The entries below are the detail behind these, newest first.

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

- **A draw wholly outside the view is not made (`MW2_VIEW_CULL=1`, off unless
  set)**. Advanced Warfare culls an object by its box and then draws every
  surface of an object it keeps; on the Switch a triangle costs its vertices
  whether it is seen or not. A draw of 128 triangles or more whose every
  vertex lies beyond one plane of the view is left out, by the draw's own
  vertex program and constants, so the picture is the one it was
  ([docs/rendering.md](docs/rendering.md), "A draw wholly outside the view";
  `tests/view_cull_test.cpp`, 676 checks). On a console, the campaign, one
  launch with the key in turn: Induction's first checkpoint, the scene's pass
  29.94 to 21.10 ms and 22.9 to 28.0 frames a second (the scene alone), the
  renderer's thread 18.7 to 19.1 ms; Recovery 34.5 to 35.0. In the
  multiplayer it has run on a PC only (title update 17, Retreat, six bots):
  33 draws and 22,000 of about 177,000 triangles a frame left out, and 200
  recorded frames replayed three times are byte for byte the same pictures
  with the key unset and with it in every form (on, every draw asked afresh,
  nothing kept, every buffer watched), where leaving one vertex program's
  draws out changes 599 of the 600. With it come three diagnostics that run
  only when asked for: `MW2_DUMP_DRAWS`, `MW2_TRACE_LOD`, `MW2_TRACE_LIGHTS`.
- **A dvar's value in the log (`MW2_DVAR_LOG=<name>,<name>...`, nothing when
  unset)**. Advanced Warfare's executables have no `Com_Printf`: a dvar's name
  at the console answers nothing, and `MW2_ENGINE_LOG` has nothing to show
  ([docs/switches.md](docs/switches.md)). The named dvars are read out of the
  dvars themselves instead, found as the title registers them (the routine
  the graphics levels already hook, in all three executables), and said as
  `dvar: <name> = <value> (default <default>)` or `dvar: <name> not found`:
  all of them 15 s after a level runs and 30 presents after each console
  line, and one alone whenever its value is not the one its last line said.
  Shown on Windows, in the campaign (Seoul) and in a match of title update
  17's multiplayer: `r_dlightLimit` and `fx_draw_omniLight` before and after
  the console lines that set them; without the key the log has no such line.
  The rules are in `tests/dvar_log_test.cpp` (32 checks). Not yet on a console.
- **Decoded XMA frames kept (`MW2_XMA_CACHE`, off by default)**. The XMA decoder
  runs on the thread that kicks it, the title's sound thread, at about 5 to 6 %
  of a core named in the console's profile (the study's figure: a ninth of a
  core, 747 frames a second). A sound the title plays again and again decodes
  the same frames again and again; Black Ops II's port keeps them
  (AlvaroEPena/bo2-360-nx, GPL-3.0, [THIRD_PARTY.md](THIRD_PARTY.md): 88 to
  90 % served, +3.8 % frames a second, their figure). `runtime/apu/xma_frame_cache.h`
  keys a frame by 128 bits over its packet, the packet this context's decoder
  was given before it, the rate and the channels, in four-way sets of 2 KB
  slots, 16 MB (`MW2_XMA_CACHE_MB`), the least recently used of a set out.
  Always, whatever the switch, the keys are counted against models of 4, 16 and
  64 MB and an `xma cache:` line every ten seconds says what each would have
  held. `MW2_XMA_CACHE=verify` decodes every frame and compares a held one with
  the decoder's (`N frames served, N compared with a fresh decode, 0 differed`);
  `on` serves it and keeps the frames the decoder was spared (64 a context at
  most) to give it before the next frame it decodes, so its state is exact
  whatever the key's depth, decodes one served frame in 1,024 and compares, and
  stops serving at the first difference; `MW2_XMA_CACHE_TURN=<frames>` takes
  turns inside one run. A sound served for more than 64 frames pays its decode
  back in bursts, so the saving is for short sounds. Tested on decoders made
  in the test (2,039 checks); nothing yet on a console (`CONSOLE-AB-xma.md`).

- **The fastfile stream decoder, written for the host and checked against the
  title's own (`MW2_NATIVE_LZX`, off by default)**. The XDK's LZX decoder is
  5.9 % of the Database thread's samples in a match with six bots on Ascend,
  and most of a level's load. Advanced Warfare has the same function in
  all three executables (`sub_82152CC8` in the update's multiplayer,
  `sub_82147A48`, `sub_8264C168`), instruction for instruction, and
  `runtime/native_lzx.h` is Black Ops II's port's decoder
  (AlvaroEPena/bo2-360-nx, GPL-3.0, [THIRD_PARTY.md](THIRD_PARTY.md))
  adapted to it, whose measurement there was 1.9 times the recompiled
  function a call. `runtime/native_check.h` is the checked phase later
  natives reuse: `verify` makes every call with the title's own and holds it
  against the native one (every byte written, r3, the callee-saved registers,
  the state) and says `N calls held against the title's own, 0 differed`;
  `on` makes the calls natively, holds one in 1,024 and switches the native
  one off at the first difference; `MW2_NATIVE_LZX_TURN=<frames>` takes turns
  inside one run. An `lzx:` line every ten seconds says the calls and the
  time a call and a MB take each way. Tested against the title's own
  recompiled function in all three trees (4,000 random states and 60 made
  streams each: 0 differed) and against streams made by an encoder in the
  test; the console's runs are in `CONSOLE-AB.md`.

- **Graphics levels: `MW2_PRESET` (Advanced Warfare, all three executables)**.
  High (the Xbox 360's own settings), Medium, Low, Very low and Lowest, each a
  table in `runtime/graphics_preset.h` with what a player loses beside it, a
  Graphics level row in the launcher, and `MW2_PRESET_TURN` to run the five in
  turn inside one match for a measurement. The dvars are asked for through the
  title's console, read back, and logged one line each (`asked 1200, reads
  1200`, or `REFUSED`); the cheat flag is lifted only for the preset's own
  write and put back. No level raises a setting above High, and a draw
  distance is never set beyond the map's. In a multiplayer program on a
  network the cuts that change what a player sees of another are held back
  (`MW2_PRESET_ONLINE=1` lifts it). Unset, the port is as it was. The wait for
  a dvar's answer counts from the console's hand-over of the line: a level
  chosen at the start is no longer said `REFUSED` before the title's console
  has run (and left alone for the run), and a dvar that took later than the
  wait is held from there (`console::Waiting`). Not yet run
  on a console: the levels and their dvars are checked against the three
  executables' registrations (`tools/aw_dvar_atlas.py`, `tests/graphics_preset_test.cpp`).
  The levels and most of their numbers are bo2-360-nx's (AlvaroEPena/bo2-360-nx,
  GPL-3.0; THIRD_PARTY.md).

- **Worker2's walk of the job queues, made natively: `MW2_WORKER_WALK`**
  (Advanced Warfare, all three executables). The console's profile has
  `sub_8227E5A0` (the engine's Worker2 loop) at 19.6% of that thread's samples:
  the thread takes two of the 35 command types and goes round its walk at once,
  finding nothing, whenever the shared hint word names another type, until
  another worker has run it. `MW2_WORKER_WALK=off|verify|on` (the checked phase of
  `native_check.h`, copied from branch `nx-stream`) counts and times the title's
  own, holds a native walk against it, or runs the native one, with a `_TURN`
  to alternate them in one run; `MW2_WORKER_WALK_POLL` chooses what replaces
  going round (yield, the default, spin, sleep, return). Off, as it was. Not
  yet run on a console: the walk is held to the title's own on 40,000 states
  and under real threads (`tests/worker_walk_test.cpp`: each command run once,
  Worker2 only its types, none left). The waits' design follows
  bo2-360-nx's (AlvaroEPena/bo2-360-nx, GPL-3.0; THIRD_PARTY.md).

- **Frame rate at the console's own clocks: what a frame waits for, and what
  was cut**. What a match with six bots waits for
  depends on its map. Retreat waits for the graphics chip in four of its
  seconds in five (3 December's runs of seven maps). Ascend, which the runs
  of 4 December measured, waits for the chip in a third of its seconds and
  for a processor core in half: every core is 95 to 99% busy in play there,
  the game's threads on 3.0 to 3.4 of the four and other programs on the
  rest. The display is not what either waits for: frames come 21 to 50 ms
  apart whatever the screen's 16.7 ms, and the renderer waits for the window
  1 to 8% of the time. Exo Zombies and the campaign wait for the chip.
  - `MW2_SCENE_FLOOR=<percent>` lets the scene be drawn below 58% of its
    width while the chip is late (52, 46 or 40): a softer picture for more
    frames, a player's choice. `MW2_SCENE_SHARE=46,600,58` compares two
    steps in one run.
    On the console (4 December 2026, two shares in turn inside one launch):
    at 46% the campaign's Recovery runs 40.4 frames a second against 37.5
    and Induction's heaviest view 18.0 against 17.0; a match on Retreat or
    Ascend gains nothing; at 40% Exo Zombies gains one to two. The picture
    is plainly softer, so it is a choice, and the campaign's alone: the
    launcher's **Campaign picture** row (Sharper by default; Softer is
    `MW2_CAMPAIGN_SCENE_FLOOR=46`, which the multiplayer does not read).
  - The renderer's thread does less for each draw: larger tables in front of
    the maps a draw asks, a texture bound again without being looked up, the
    texture cache asking only the images at a range of memory (the Android
    runtime's cuts of 2 December). The PC's replay of 200 frames of Ascend
    with six bots signs every frame the same with them and without, also
    with one texture upload in seven refused. On the console, the two in
    turn inside one match (`MW2_DRAW_CUTS_TURN=600`): 18.1 ms of the thread a
    frame with them against 20.0, and 37.7 frames a second against 36.6.
    `MW2_DRAW_CUTS=0` is the thread as it was. About 1 MB more memory.
  - With `MW2_REPORT=1` the Switch's log now ends with what each of the
    game's threads took of a core in play, and their sum. With
    `MW2_HEARTBEAT` beside it a `cores:` line a heartbeat says what each
    core idled, what each thread took and at which priority, what the
    process's unnamed threads took (the driver's and the like) and what went
    to other programs; the title's own names for its threads are in it
    (Server, Backend, Worker0), and where the kernel says, the shares core
    by core.
  - Letting the game's main thread and its frame threads onto the ring
    consumer's core while that waits was measured and is not taken: with
    the view held equal the launches with it lie inside the spread of those
    without, since that core idles only 4 to 7% of a match
    ([docs/runtime.md](docs/runtime.md#the-switchs-cores)).
  - The sound is a third of a core at the highest priority: the log's `xma:`
    line now says what decoding took of the thread that kicks it, and what
    opening codecs did.
  - **Nintendo's highest clocks and the overclock are not asked for on a low
    battery**: under 30% without a charger that gives enough the game keeps
    the console's own clocks, and gives back the ones it holds when a run
    comes to that (the launcher's **Clocks** row and the log's `clocks:`
    line say so).
    `MW2_CLOCKS_TURN=<frames>` has a choice and the console's own take
    turns inside one run, to measure what the choice is worth: a measuring
    tool, in a build configured with `-DAW_NX_CLOCKS_TURN=ON` and in no
    player's.
  - `MW2_FPS_AUTO=1` was measured on the Switch and is not a launcher
    choice: on Ascend it held a match to 30 from the level's opening on (29
    frames a second against 35 without it), and with a 40 step
    (`MW2_FPS_STEPS=60,40,30`) it went to 30 after 18 seconds and stayed
    there (27 against 34 to 41). The launcher's 30 is the same hold.
  - `MW2_CHIP_CUTS=all` leaves out two things the graphics chip was asked
    for every frame: the title's clear of a depth target nothing was written
    into since the last (three of a match's four clears a frame, 6.9 of
    9.3 MB), and the copy of the frame before the display's colour table,
    which now reads the frame itself. The PC's replay signs every frame the
    same with them, without, and in turn (`MW2_CHIP_CUTS_TURN`). On the
    console, both and none in turn inside one launch (4 December 2026): the
    same picture in every look, and the chip's frame 0.9 ms shorter on
    Retreat with six bots, 0.8 in its lobby, 2.6 on Ascend, 0.9 on a frame
    of the campaign held still (56.3 ms against 57.3), 1.0 in Recovery (40.0
    frames a second against 37.7) and 0.3 to 5.7 in four Exo Zombies
    matches. So the Switch build takes both by default; `MW2_CHIP_CUTS=0`
    is the frame as it was
    ([docs/rendering.md](docs/rendering.md#what-the-chip-is-asked-for-besides-the-draws)).
  - The command stream can be recorded and played back without the game
    (`MW2_RECORD_STREAM`, `MW2_REPLAY_STREAM`) and every frame's pixels
    signed (`MW2_FRAME_HASHES`), as in the Android runtime: what shows a
    change draws the same frames, and what a draw costs the renderer's
    thread ([docs/rendering.md](docs/rendering.md#timing-the-ring-consumer)).
    A PC or a phone records; the Switch refuses to, its heap having no room
    for the recorder's copy of the memory.
  - `MW2_TIME_PASSES` lists the frame's way to the presented image (the
    copy and the display's colour table) as a row of its own, and
    `MW2_TRACE_PACING` fits the Switch (24 MB) and names its threads;
    `tools/pacing_table.py` reads it.
  - **Three driver paths the Mesa patch carries and the renderer never
    asked for** (the Black Ops II port's `bo2-360-nx`, GPL-3.0, switches
    them on), each off until a console run has shown it:
    `MW2_NVK_STATE_COPY=1` (a pipeline bind copies only the fixed-state
    groups whose fingerprint differs; exact, and Mesa compares it with the
    usual copy on its first 20,000 binds and one in 1,024 after, turning it
    off on a difference),
    `MW2_NVK_COPY_ENGINE=1` (image-to-image copies on the copy engine: it
    moves work from the recorder thread to a chip that Retreat already
    waits for) and `MW2_NVK_KIND_VIEWS=1` (one mapping of a texture block per
    memory kind). Each has a `_TURN` that has it and the old path take
    turns inside one launch, and `MW2_REPORT=1` logs what each did every 10
    s. The log's `nvk: driver paths` line says the three states at start.
    Not run on a console: the PC checks that the structures the renderer
    reads match the patch (`ctest nvk-switch`).
  - **Build options for how the runtime is compiled** (the Black Ops II port
    builds all of its code with `-O3`, LTO and profile-guided optimisation
    and reports +9.8% from LTO and +9.0% from PGO on theirs; here the guest
    code is clang's static library, which these do not touch, and only the
    runtime, the renderer and the XMA decoder are GCC's):
    `-DAW_NX_RUNTIME_O3=ON` takes `-O3` for the files the console's profile
    names (the renderer and what feeds it, the kernel's waits, the sound and
    the decoder's hot files), `-DAW_NX_RUNTIME_LTO=ON` links the runtime and
    the decoder with `-flto`, and `-DAW_NX_RUNTIME_PGO=generate|use`
    prepares GCC's profile counters (written to `sdmc:/aw-nx/pgo` at
    `exit()`; the training run is a console's). All off by default; the
    frame pointer stays, since the crash report, the hang dump and
    `MW2_PROFILE` walk it. All three programs build with the options on and
    off on a PC; none has run on a console. `-O3` adds 113 KB of code to a
    40 MB program, LTO takes 120 to 150 KB off it
    ([docs/runtime.md](docs/runtime.md#how-the-switchs-runtime-is-compiled)).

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

- **The console's own clocks come back after a game the system ended, also
  when the console had been docked and taken out again** (consoles without
  Horizon-OC, with **Clocks** at Nintendo's highest or Overclock). While the
  game holds the clocks it keeps `sdmc:/aw-nx/clocks.txt`, and a start that
  finds the file puts back what a run the system ended had left. The file
  names the mode its rates are for, docked or in the hand, and was written
  again only when a mode's own rate was new to the game: docked and taken
  out again, it went on naming the dock, and the next start in the hand left
  the clocks where the ended run had them, until the console was next
  docked, taken out or put to sleep. The file now names the mode the console
  is in, and is written before the game's rates are set again in that mode
  (`runtime/switch/clock_choice.h`'s `Stale`; the sequence is in
  `tests/clock_choice_test.cpp`). Shown by that test on a PC; no console has
  run it.

- **What the title reads, counted, and the image packs' re-reads paced like a
  disc** (`runtime/kernel/read_pace.*`). The log now says every ten seconds
  and at the end what the title read, by kind of file (the image packs, the
  other packs, the fastfiles, the movies) and by thread: reads, MB, how much of
  it was read before in the run, the time in the reads (`io:` lines), with the
  image pool's moves of the same ten seconds beside them (`image pool:`). That
  settles what the 4 December runs could not tell: whether the streaming is
  bound by its reads or by the pool's own work (on one map the pool moved
  85,005 blocks in 292 s, and the Database thread's top three functions were
  the pool's allocator search, the fastfile decoder and a memmove).
  `MW2_READ_PACE=<MB/s>` holds the image packs' re-reads to a rate, as Black
  Ops II's port for the Switch does for its `.ipak` files (4 MB a second in a
  match, where its game read 6.4: 4.3 % more frames in its own A/B on a
  console; the design is AlvaroEPena/bo2-360-nx's, GPL-3.0): a first read, a
  level's load and every other file go at the card's speed. Off unless set, and
  no console has run it; `MW2_READ_PACE_TURN=<frames>` has paced and not paced
  take turns inside one match ([docs/switches.md](docs/switches.md)).

- **The Switch's fourth core, by choice**. `MW2_CPU_CORES` (the launcher's **CPU
  cores** row) says what the game does with core 3, which the system keeps and
  which a process has only if its NPDM allows it: a forwarder made in Sphaira
  with CPU Cores 4, or a patched `hbl.nsp`. Unset is the placement every run
  has had, every thread allowed on it. `3` keeps every thread, the ones libnx
  makes included, to cores 0 to 2. `4` is `3` with rules
  (`MW2_CPU_CORES_RULES`; by default `Server` shares core 3 and the sound's
  mixer has it alone, at its priority), a meter of core 3 read every second
  (the log's `core3:` lines) and a failsafe that puts every thread back on
  cores 0 to 2 when the threads pinned there hold over 85% of it for 2 s.
  `MW2_CPU_CORES_TURN=<world frames>` takes the three in turn inside one run,
  for `frame_table.py --ab`. With three cores the log says so and nothing
  changes. The key replaces `MW2_CORE3` (`3` is `MW2_CORE3=0`). The clamp, the
  rules, the meter and the failsafe are bo2-360-nx's design, written again for
  this game's threads ([docs/fourth-core.md](docs/fourth-core.md),
  [THIRD_PARTY.md](THIRD_PARTY.md)). Tested on a PC (`tests/core3_test.cpp`,
  `tests/hbl_core3_test.py`); no console run yet, and what it is worth is for
  one to say. `switch/dev/hbl_core3.py` gained `--show` and `--like-forwarder`.

- **The launcher's settings with the new rows.** Graphics level and CPU cores
  are two rows more, and Clocks has Handheld boost: 21 settings, under which
  the Clocks row's text (14 lines) no longer fitted above the status line.
  The list now shows as many of its rows as leave the chosen setting's text
  whole, the chosen row among them, and the header says which (`SETTINGS 5 to
  21 of 21`); with any other row chosen the whole list is drawn, as before.
  Built for the Switch; not yet seen on a console's screen.

- **`MW2_TIME_PASSES` tells a pass's depth from its colour.** The campaign's
  scene is one rendering instance, its depth drawn alone and then its colour
  (a third of its triangles are for depth alone), and the pass timer gave the
  two as one figure: 26 to 27 ms of the Switch's chip a frame at Induction's
  first checkpoint, whatever the scene's size. A timestamp is now written
  where the draws' colour write mask changes inside an instance, and each such
  pass has a row of its own after the table: depth alone and colour, each
  with its ms, draws and triangles a frame. The table's rows are as they
  were; without the key nothing is written or asked of the driver
  (`tests/pass_split_test.cpp`). No console has run it yet.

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
