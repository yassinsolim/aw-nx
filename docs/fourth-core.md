# The Switch's fourth core

The Switch has four ARM cores and the system keeps one of them. A game started
the usual way has cores 0 to 2; a process whose NPDM allows it has core 3 too,
and then every thread of the game may run there beside the system's services.
This page says why that needs care, what `MW2_CPU_CORES` does about it, how a
player's console has the core at all, and what the game's log says about it.

The design follows [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) (GPL-3.0,
`sdk/src/ui/switch_core3.cpp` at dd18996: the clamp, the rules, the meter and the
failsafe), written again here for this game's threads
([THIRD_PARTY.md](../THIRD_PARTY.md)). The code is `runtime/switch/core3_switch.h`
(the rules and the arithmetic, tested on a PC by `tests/core3_test.cpp`) and
`core3_switch.cpp` (Horizon's side).

## In short

| `MW2_CPU_CORES` | The game's threads |
|---|---|
| unset (the default) | every thread may use core 3 where the process has it, as every run of this port has so far: nothing here does anything |
| `3` | every thread is kept to cores 0 to 2, whatever the process has |
| `4` | as `3`, and the threads a rule names may use core 3: `Server` shares it and the sound's mixer has it to itself, by default (`MW2_CPU_CORES_RULES`). A meter reads core 3's load every second, and a failsafe gives the core back if the threads pinned there hold more than 85% of it for 2 s |

The launcher's **CPU cores** row writes it (Automatic, 3 cores, 4 cores). With a
process that has only the application's three cores every value does the same,
which is nothing: the log says so (below). `MW2_CPU_CORES_TURN=<world frames>`
has the placements take turns inside one run, so that the log and the report say
what each was worth on the console in hand.

The key replaces `MW2_CORE3`, which is not read any more: `MW2_CPU_CORES=3` is
what `MW2_CORE3=0` was, and the log warns if the old key is still in `.env`.

## Why core 3 needs care

What was read for this, and what it says:

- **The system's services live there.** Every sysmodule of Atmosphère declares
  `default_cpu_id: 3` in its NPDM (`stratosphere/<name>/<name>.json`: `sm`, `spl`,
  `boot`, `htc`, `dmnt`, `ams_mitm`, `creport`, `loader`, `ncm`, `pgl`, `pm`,
  `fatal`, `erpt` and the others, with main thread priorities 15 to 49). Those are
  Atmosphère's own; that the stock services run there too is what the other
  ports' notes say, and what this game's console is consistent with: other
  programs take 0.55 to 0.68 of a core while the game runs, as much at the menu
  as in a match ([runtime.md](runtime.md#the-switchs-cores)).
  The system keeps a quarter of the processor on both Switches
  ([Ars Technica on the Switch 2's specifications](https://arstechnica.com/gaming/2025/05/new-switch-2-specs-show-large-performance-dip-in-undocked-mode)).
- **The kernel does not time-slice there as it does elsewhere.** Atmosphère's
  kernel rotates the scheduled queue of one priority every 10 ms per core:
  priority 63 on core 3 and priority 59 on cores 0 to 2
  (`libmesosphere/include/mesosphere/kern_k_dpc_manager.hpp`,
  `source/kern_k_dpc_manager.cpp`: the preemption thread). libnx's `thread.h` says
  the same of the user's side: "0x3B is a special priority on cores 0..2 that
  enables preemptive multithreading (0x3F on core 3)". A thread at any other
  priority runs until it waits or a higher one is ready, and a ready thread of
  lower priority on that core waits for it.
- **A thread a process puts on core 3 above the system's services can starve
  them.** The services there start at priorities from 15 to 49; a game thread
  at 0x2A to 0x30 that does not wait (it polls, or spins for a thread that is
  not running) keeps every service of a lower priority off the
  core. bo2-360-nx reports the worst case: a Switch Lite froze whole, a hard
  reset, when its threads pinned to core 3 held it above the services, "probably
  spinning while they waited for the Server". Their failsafe is the answer, and
  so is ours. What a hogging thread costs short of a freeze is [INFERENCE] from
  what core 3 serves: file reads, sockets, the graphics driver's calls and input
  come back late to every thread that waits for them, the game's included.
- **The kernel moves threads onto idle cores.** A ready thread whose mask allows
  an idle core is migrated to it (`kern_k_scheduler.cpp`: "Idle cores are bad.
  We're going to try to migrate threads to each idle core in turn"). A thread
  allowed on core 3 is therefore moved there whenever core 3 is idle, and once
  there it keeps the core until it waits, against any service of a lower
  priority that becomes ready meanwhile.
- **libnx gives every new thread the whole process mask.** newlib's
  `__syscall_thread_create` makes the thread, then `svcSetThreadCoreMask(handle,
  -1, <the process's cores>)`, then starts it (`nx/source/runtime/newlib.c`). On a
  process with core 3 that spreads every thread nobody placed over it: the
  driver's, the network's, the timers'. A placement that is to keep threads off
  core 3 has to act on those as well, and it does: every thread the process makes
  goes through an entry that applies the placement before the thread runs
  (`core3::WrapEntry`, through the `--wrap=threadCreate` the build already had).
- **What may be asked is the process's.** A thread's mask must be a subset of its
  process's, and a thread whose mask loses the core it is on goes to its ideal
  core, else to the highest core of the new mask
  (`svc/kern_svc_thread.cpp`, `kern_k_thread.cpp`). The priorities a process may
  set are its NPDM's: `hbl.nsp` has 28 to 59, so a rule asking for 63 there is
  refused at start and the thread keeps its own priority; a Sphaira forwarder
  made with CPU Cores 4 has 28 to 63.

### What this game's placement does today

On the owner's console (a patched `hbl.nsp`: the log's `switch: the process may
run on cores 0xF; its threads use 0xF`) the threads' masks are
[runtime.md](runtime.md#the-switchs-cores)'s table: the ring consumer on core 2
alone; the recorder, the title's main thread, `Server`, `Backend` and the sound's
threads on cores 0, 1 and 3 (`0xB`); the three job workers, the presenter and the
shader compilers on all four. Every core is 95 to 99% busy in play, the game's
threads take 3.0 to 3.4 cores and other programs 0.55 to 0.68 (Ascend, six bots,
4 December 2026). So core 3 is shared with the system in the most direct way: the
game has what the system leaves of it, and the system takes 0.55 to 0.68 of a
core wherever it runs.

An earlier AW build on another base measured the same console: the `Server`
thread alone on core 3 gained 13% on a link-time-optimised build (29.55 against
26.1 fps) and 5% on the profiled one (32.55 against 31.05), and every game
thread allowed there 7% on the profiled one. Neither is this runtime's number:
they say the core is worth having and that how it is shared decides how much.

## The placements

**Unset** changes nothing: no thread is made differently, no wrapper is active
after the start, and every mask and priority is the one `platform_switch.cpp`
asked for. It is the default for a process that has core 3.

**`3`** clamps: every thread, including the ones libnx makes, is kept to the
application's cores 0 to 2; a mask that would be empty becomes cores 0 to 2, and a
thread whose ideal core was 3 is given none. It is what a launch without the
fourth core gives, so the game's behaviour with `3` on a four-core process is the
behaviour everywhere else.

**`4`** clamps and then lets rules through. A rule is
`name[:mask[:priority]]`, comma-separated, in `MW2_CPU_CORES_RULES`:

- `name`: a thread whose name starts with it, capitals not mattering (the
  title's name for the thread, `Server`, `Sound mix thread`, `Backend`,
  `Database`, `Stream`, `Cinematic`, `Worker0`, or a name the runtime registered
  it under: `gpu ring consumer`, `recorder`, `vulkan presenter`, `shader
  compiler`, `audio worker`). The first rule that matches wins.
- `mask`: the cores it gets, a number (`0x8` is core 3 alone, `0xB` cores 0, 1,
  3). Empty or missing, the cores it would have had and core 3 as well. A thread
  alone on core 3 is pinned there.
- `priority`: the priority it runs at while the rules are in force (1 to 63; its
  own is kept without one, and is what it goes back to when the rules end). Only
  a priority the process may set counts.

The default is `Server, Sound mix:0x8:0x2A`: the `Server` thread may use core 3
besides its own cores, at its own priority; the sound's mixer, which decodes the
XMA audio on the thread that kicks it (37 to 42% of a core in a match), runs on
core 3 alone at the sound's priority 0x2A. It is the shape of bo2-360-nx's default,
`Server:0xF:59, Sound Mix:0x8:43, XMA Decoder:0x8:43`, which ran their Town map on
a Switch Lite at 52.1 fps against 44.6 with three cores (their comment on
`bo2zm_core3_threads`), with this game's threads: it has no XMA decoder thread of
its own, the sound's mixer is the one that decodes. Which rules are worth having
on a console is for its own run to say (`_TURN` below); `Server` alone, or the
background threads (`Database,Stream,Cinematic`), are the other candidates.

Keep to one rule that pins a thread alone to core 3. Two threads pinned there at
different priorities starve each other if the higher polls for the lower, which
is how bo2-360-nx's Lite froze; the log warns when more than one rule pins.

### The failsafe

A meter thread lives on core 3 alone at priority 0x28, above every thread of
ours (the sound's is 0x2A), and wakes four times a second to read a clock. Each
second it reads core 3's idle time (the kernel answers it only to a thread
running there) and the processor time of each thread pinned there. When those
threads hold more than `85` percent of the core for `2` seconds in a row, with
the rules in force, **every thread goes back to cores 0 to 2, the rules stay off
until the next start**, and the log says so (`core3: FAILSAFE`). The numbers are
`MW2_CPU_CORES_FAILSAFE=<percent>[,<seconds>]`; `0` turns it off. It does not act
for the other placements: nothing of ours is pinned there.

`MW2_CPU_CORES_SPIN=<percent>` (1 to 90) starts a thread that works that share of
every 100 ms on core 3 at the lowest priority, named by a rule of its own so that
it is pinned. With `MW2_CPU_CORES=4`, `MW2_CPU_CORES_FAILSAFE=20,2` and
`MW2_CPU_CORES_SPIN=40` the failsafe is seen to act within about three seconds
without risking the console. It is a test, not a setting.

### The turn

`MW2_CPU_CORES_TURN=<world frames>` changes the placement every that many drawn
world frames (menus and loading do not count), in the order *today's*, *by rule*,
*three cores*, and again, from the placement `MW2_CPU_CORES` gives. The report's
second-by-second lines carry the arm (`cores: the fourth for every thread`,
`cores: the fourth by rule`, `cores: three`), so
`frame_table.py --ab` reads fps and frame times by arm out of the one run, which
is the only comparison that holds when matches differ as much as they do. A
failsafe trip ends the turn and goes to three cores (`cores: three, after the
failsafe`).

## What the game checks at its start and says

At the first call that needs it (the main thread's affinity, after `.env` is
read) the game asks the kernel for its process's cores and priorities and says,
as it always did,

```
switch: the process may run on cores 0xF; its threads use 0xF
```

**With three cores**, a Homebrew Menu launch or a forwarder made the usual way,

```
switch: the process may run on cores 0x7; its threads use 0x7 (the launch keeps core 3 out: docs/fourth-core.md)
core3: the process has cores 0x7 only, the application's three; the fourth is the system's (docs/fourth-core.md says how a launch has it). Nothing here is changed
```

and nothing else happens: no meter, no wrapper, every key above inert. With
`MW2_CPU_CORES=4` it is a warning (`core3: the process has cores 0x7 only: the
system keeps the fourth, and this launch cannot give it ...`). The launcher's CPU
cores row says it too (it reads the same mask): "This start has three cores: this
row does nothing now."

**With four cores** the game adds

```
core3: process cores 0xF, priorities 28 to 59. Placement: <the placement> (MW2_CPU_CORES <value>). Turn: <none or the frames>. Meter: <not running, or reads core 3 every second, a line every 10 s>
core3: rules, in force with the fourth core asked for by rule: "Server": its own cores and core 3, its own priority; "Sound mix": cores 0x8, priority 0x2A. Failsafe: the rules end when our pinned threads hold over 85 % of core 3 for 2 s
```

and, a thread at a time, `core3: the thread "Sound mix thread" (handle ...) is
named by the rule "Sound mix" (cores 0x8, priority 0x2A): placed`. Every
`MW2_CPU_CORES_LOG` seconds (10; 0 for none) the meter's line:

```
core3: last 10 s, the fourth core for the threads the rules name: core 3 busy 91 % (idle 9 %), the busiest second 98 %; our threads pinned there 38 %; the rest, 53 %, is the system's and any thread of ours that may run on it (all of ours take 321 % of a core over every core they may use); pinned there: Sound mix thread 38 %
```

(figures made up for the form; none are measurements). Reading it: *busy* is all
of core 3; *pinned* is what the threads put alone on core 3 took of it, which is
exactly ours; *the rest* is the system's, and under today's placement also any
thread of ours that was let onto the core, which the kernel's accounting cannot
separate (it keeps no thread's time by core). Under `3` the rest is the system's
alone, which is the number to take as what the system asks of core 3. A placement
change is a line of its own, `core3: now cores 0 to 2 for every thread (the turn):
N threads placed`.

The meter's lines are written as they come, not folded as repeated lines are.

## The forwarder route (documentation, not an installer)

Nothing here installs anything on a console, and the repository holds no tool
that writes to one. A player who wants the fourth core has two ways to start a
process that has it:

1. **A forwarder made with CPU Cores 4 in Sphaira.** In Sphaira's homebrew list,
   highlight the launcher `aw-nx.nro` and choose **Install Forwarder**; the
   editor has a **CPU Cores** row that reads *3 (Default)* and, changed, *4
   (Advanced)*. Choosing 4 asks for confirmation: "4 CPU Cores. Core 3 is shared
   with system services. Only enable this for homebrew that manages thread
   affinity correctly; unrestricted use can cause system lag or instability."
   That is what this page's rules are for. The forwarder's NPDM then carries the
   ThreadInfo kernel capability **`0x030073F7`**, where a Homebrew Menu launch has
   `0x020073B7` ([Switchbrew's NPDM page](https://switchbrew.org/wiki/NPDM): bits
   4 to 9 the lowest priority, 10 to 15 the highest, 16 to 23 the first core, 24
   to 31 the last): priorities 28 to 63 and cores 0 to 3, against 28 to 59 and
   cores 0 to 2. Start the game from the forwarder's new HOME menu icon, not from
   the Homebrew Menu. The steps are bo2-360-nx's README's; the row, its words and
   the capability are read from the source of the Sphaira they point to
   (`NaGaa95/sphaira`: `source/owo.cpp:442-453`, `source/ui/forwarder_editor.cpp`).
   None of it was tried on a console by the change that wrote this page.
2. **An `hbl.nsp` patched for it**, for a console that always runs homebrew this
   way: `python3 switch/dev/hbl_core3.py hbl.nsp hbl_core3.nsp` raises the highest
   core to 3 and leaves the priorities at 28 to 59 (`--like-forwarder` writes
   `0x030073F7` whole; `--show` prints what an NSP allows and writes nothing).
   Keep the original; the README has the steps.

Either way the log's first lines say what the process was given. A rule that
asks for priority 63 needs the forwarder's word: with the patched `hbl.nsp` it is
refused at start (`core3: rule "...": priority 0x3F is not one this process may
set (28 to 59): its own is kept`).

## The Switch 2

The Switch 2's application has every core its mask has, and there is no system
core to keep it off; `MW2_CPU_CORES` is the Switch's, and the module is inert
there (`MW2_SWITCH2`), with a line saying so. The launcher has no row.

## Sources

Read for this page: Atmosphère (`Atmosphere-NX/Atmosphere`: `libraries/libmesosphere`'s
`kern_k_dpc_manager.hpp`/`.cpp`, `kern_k_thread.cpp`, `kern_k_scheduler.cpp`,
`svc/kern_svc_thread.cpp`; the `stratosphere/*/*.json` NPDMs), libnx
(`nx/include/switch/kernel/thread.h`, `nx/source/runtime/newlib.c`),
Switchbrew's [NPDM](https://switchbrew.org/wiki/NPDM) and
[SVC](https://switchbrew.org/wiki/SVC) pages (InfoType `ThreadTickCount`: "0-3
gets specific core CPU ticks", which Atmosphère's kernel does not answer on the
owner's console, so the meter splits time by thread and never by core), bo2-360-nx's `switch_core3.cpp` and its
default rules, Sphaira's forwarder editor and `owo.cpp`, and this port's own
console reports (`runtime.md`). Nothing on this page was run on a console by the
change that wrote it: the console runs it asks for are in its
`CONSOLE-AB.md`.
