# The runtime

`runtime/` is the host side of the recompilation. It stands in for the Xbox
360: it reserves the guest address space, loads the title's image, provides
the kernel and XAM imports, runs guest threads on host threads, and executes
the GPU command stream through Vulkan and the audio hardware through SDL.

MW2 links D3D9 and XAudio2 statically, so both are recompiled guest code. The
runtime meets the title at the kernel imports (`Vd*` for the GPU, `XAudio*` and
`XMA*` for sound) and, where it needs more than those show, by hooking
individual guest functions.

| topic | doc |
|---|---|
| the GPU seam: ring buffer, flip handshake, D3D9 hooks | [d3d9-seam.md](d3d9-seam.md) |
| shaders, textures, render targets | [shaders.md](shaders.md), [textures.md](textures.md), [rendering.md](rendering.md) |
| sound | [audio.md](audio.md) |
| saved games and the profile | [saves.md](saves.md) |
| networking and the online services | [multiplayer.md](multiplayer.md) |
| security fixes in the network code | [security.md](security.md) |
| switches | [switches.md](switches.md) |

## Guest address space

The recompiled code addresses memory as a 32-bit offset from one host base
pointer, so the whole 4 GiB guest space is a single reservation
(`guest_memory.*`). A guest pointer is dereferenced as `base + address`, with
nothing in between to translate or hook.

| guest range | contents |
|---|---|
| `0x82000000`..`PPC_IMAGE_BASE + PPC_IMAGE_SIZE` | the XEX image |
| image end .. `+ PPC_CODE_SIZE * 2` | the function table `PPC_LOOKUP_FUNC` indexes |
| `0x84600000`..`0xA0000000` | virtual heap (`NtAllocateVirtualMemory`, stacks, thread blocks) |
| `0xA0000000`..`0xC0000000` | physical heap (`MmAllocatePhysicalMemoryEx`), 512 MB |
| `0xC0000000`..`0xE0000000` | the same 512 MB again |

The physical range is exactly the console's 512 MB of RAM because the title
turns a virtual address into a physical one by masking off the top three bits,
which only round-trips when the heap ends at `0xC0000000`.

The console reaches its RAM through several address windows, and the title uses
two of them for the same bytes: D3D9 hands the command processor addresses
formed as `(address & 0x1FFFFFFF) - 0x40000000` (the `0xC0000000` window) and
later reads its own structures back through them. The second window is
therefore the same memory, not a copy: one shared memory object is mapped at
both `0xA0000000` and `0xC0000000`.

- **Linux**: the space is one `MAP_NORESERVE` anonymous mapping, backed on
  first touch; the physical bank is a `memfd` mapped `MAP_FIXED | MAP_SHARED`
  over both windows.
- **Windows**: a view can only replace a placeholder of exactly its size, so the
  space is reserved with `VirtualAlloc2(MEM_RESERVE_PLACEHOLDER)`, split at the
  two windows, the bank mapped into both with `MapViewOfFile3`, and the rest
  turned into an ordinary reservation. This needs Windows 10 1803 or later.
  Windows only backs committed pages, so the fault handler commits a reserved
  page (in 64 KB chunks) the first time the guest touches it, as Linux does by
  itself.

### Heaps

`kernel.cpp` keeps two heaps, virtual and physical. Freed blocks are merged
with their neighbours and reused first-fit, and are zeroed when handed out
again, as the console's pages come. Everything above a heap's high-water mark
has never been used and is already zero.

`MmAllocatePhysicalMemoryEx` aligns every block to at least 64 KB, whatever
alignment the caller asks for. The console serves physical memory in 64 KB
pages (16 MB for the largest requests), so a title never sees a large block at
an odd 4 KB offset, and MW2 depends on it: it takes one 444 MB block for nearly
all of its memory, asked for with 4 KB alignment, and on a base that is only
4 KB aligned its own sub-allocators corrupt the script compiler's data during
level loads.

`MmGetPhysicalAddress` (`kernel::ToPhysical`) is exactly the sequence the title
inlines: `(va & 0x1FFFFFFF) + (((va >> 20) + 0x200) & 0x1000)`.
`kernel::FromPhysical` goes the other way for the GPU side; it prefers the
physical heap, since everything the GPU is handed comes from there.

## Loading the image

`main.cpp` gets the image one of two ways (`runtime/install/`):

- **A player's start** (no arguments): the executable works from its own
  folder. It reads `game/default.xex` or `game/default_mp.xex` and takes it
  only if its SHA-256 is the one CMake baked in from `mw2/` (another region or
  another version has other code at other addresses), then decrypts and
  decompresses the XEX2 in memory, where it has either (`install/xex.cpp`,
  `install/crypto.cpp`). With no such executable there -- nothing installed,
  or an install of another version -- it starts `mw2-launcher` beside it and
  ends; installing is the launcher's ([building.md](building.md#the-launcher)).
- **A development run** names the image and the game folder:
  `./build/mw2 mw2/default.pe mw2/game`. The image is the flat PE that
  `tools/xexdump.py` writes; the disc version also takes the disc's XEX
  itself, decrypted on the way in.

The campaign and the multiplayer are two executables, and the title's menus
go from one to the other with `XamLoaderLaunchTitle`, after leaving what the
other should know with `XamLoaderSetLaunchData` (1000 bytes it reads back at
its own start). Here they are two programs: the call ends the run, and once
the window and the sound are let go it starts `mw2-sp` or `mw2-mp` beside the
running one, with the launch data in the `MW2_LAUNCH_DATA` environment
variable (`kernel/misc.cpp`, `install/install.cpp`). A development run only
logs the request, since nothing tells it where the other build and its image
are.

The image is copied to `PPC_IMAGE_BASE`, and every recompiled function from
`PPCFuncMappings` is written into the function table, so an indirect call
finds its target with `PPC_LOOKUP_FUNC`. The main thread then gets a 1 MB guest
stack and a thread block, and enters the XEX entry point (`T_ENTRY_POINT` in
`title.h`). The guest never returns in practice. A run ends through
`crash::RequestExit` (the window closed, a run deadline), through a fault, or
when the title calls `HalReturnToFirmware`; the first two print the same
end-of-run reports. On the Switch the HOME menu's Close Software ends it
through `crash::RequestClose`: the same writes and reports, and nothing
destroyed, because the system ends the process 15 seconds after it asked.

## r13, the KPCR and thread ids

`r13` is the Xbox 360 thread pointer: it points into the KPCR, and the
recompiled code makes around 1100 r13-relative accesses. `kernel::CreateThreadBlock`
allocates one block per guest thread:

| part | size | notes |
|---|---|---|
| KPCR | 0x8000 | `r13` points 0x4000 in, so negative offsets stay inside |
| KTHREAD | 0x1000 | also the thread object's dispatcher header |
| TLS | 0x200 | a copy of the image's TLS template (from the PE's TLS directory) |

| field | offset |
|---|---|
| `KPCR.TlsData` | r13 + 0 |
| `KPCR.CurrentThread` | r13 + 256 |
| `KPCR.CurrentProcessorNumber` | r13 + 268 (byte) |
| `KTHREAD.ThreadId` | KTHREAD + 332 |

Rules the block has to satisfy:

- The thread id must be real. The recompiled `GetCurrentThreadId` reads
  `[[r13 + 256] + 332]`, and IW4's render lock compares thread ids; with every
  thread reporting 0 the lock's owner test is always true and its ticket lock
  deadlocks. The main thread is id 1; created threads draw from 2 upwards, so
  code running from XAudio2's voice callbacks does not pass the title's "is
  this the main thread" checks.
- `TlsData` must point at a populated TLS block: the CRT hangs its per-thread
  allocator off it, and a null pointer sends every thread to one pool at
  address 0.
- The processor number must be the one the thread was put on. IW4 dispatches on
  the byte at r13+268 (the renderer's command-buffer jobs are only accepted on
  processors 1 and 2), and XAudio2's workers wait for each other by processor
  number. `ExCreateThread` takes it from the top byte of the creation flags and
  `KeSetAffinityThread` from its affinity mask, each a one-bit mask over the six
  hardware threads.

## Kernel and XAM imports

Every import is a function `__imp__<Name>` the recompiled code calls. The
runtime implements them with `PPC_FUNC(__imp__<Name>)` in `runtime/kernel/`:

| file | what |
|---|---|
| `memory.cpp`, `kernel.cpp` | virtual and physical memory, the heaps, thread blocks, APCs, the time stamp bundle |
| `objects.*`, `sync_objects.cpp` | the object table; events, semaphores, mutants, timers and the waits on them |
| `sync.cpp` | critical sections, spinlocks, TLS slots |
| `threads.cpp` | thread creation, resume, affinity |
| `misc.cpp` | clocks, delays, module queries |
| `files.cpp` | file I/O |
| `content.cpp`, `profile.cpp` | content packages and the profile ([saves.md](saves.md)) |
| `xam.cpp` | users, XOVERLAPPED, notifications, UI calls, sessions and Live stand-ins |
| `input.cpp` | gamepad |
| `net.cpp` | XNet and Winsock |
| `video.cpp` | `Vd*`, the GPU's kernel surface ([d3d9-seam.md](d3d9-seam.md)) |
| `audio.cpp` | `XAudio*`, `XMA*` ([audio.md](audio.md)) |

`build.sh` runs `tools/genshared.py`, which writes `ppc_recomp_shared.h` and the
list of imports the title uses, then `tools/gen_kernel_stubs.py`, which writes
`stubs_generated.cpp` beside the recompiled tree: every import no
`runtime/kernel/*.cpp` defines becomes a stub that logs its name once, counts
its calls and returns 0. The end-of-run report lists the stubs a run reached.

Two kernel exports are data, not functions, and nothing resolves them, so
`kernel::Initialise` writes them into the image:

- **The time stamp bundle** (`T_DATA_TimeStampBundlePtr`): interrupt time,
  system time and a millisecond tick count, kept current by the runtime.
  `GetTickCount` reads it, so an unresolved pointer freezes the title's clock.
- **`KeDebugMonitorData`** (`T_DATA_DebugMonitorPtr`): a pointer to a zero word,
  as on a retail console. XAudio2's mixer calls through it when the word is not
  zero.

### Clocks

Every `mftb` reads `PPC_QueryTimebase`, a 50 MHz counter, and
`KeQueryPerformanceFrequency` reports 50 MHz. The console's timebase runs at
that rate and titles assume it without asking: MW2's server thread converts
ticks to milliseconds with a constant 1/50000. System time is 100 ns ticks since
1601.

### Calling guest code from the host

`kernel::CallGuest` runs a guest function on the caller's stack, below its frame
and red zone, with the caller's r13. It restores MXCSR afterwards: the console
keeps the scalar and vector float modes in separate registers, x86 has one,
and the recompiled code tracks which mode it last set, so a callee that leaves
flush-to-zero on would make the caller's scalar code flush from then on.

### setjmp and longjmp

`Com_Error` leaves an error with the CRT's `longjmp` to the `setjmp` in the
thread's frame loop (the main loop, the renderer, the workers each have one).
Both recompiler configs name the pair (`setjmp_address`, `longjmp_address`), so
the recompiler emits host `setjmp`/`longjmp` there, saving the guest registers
at the `setjmp` and restoring them when the `longjmp` lands. Recompiled as
ordinary functions, the `longjmp` would return into the code that raised the
error, which carries on in a state the title never expects: a client dropped at
the end of a match hung in its error cleanup. A function that calls `setjmp`
keeps its registers in the context, where the host `longjmp` restores them,
although the others keep theirs in locals ([building.md](building.md)).

A host `longjmp` skips every host frame between the two, destructors included.
Runtime code that calls back into guest code -- a hook's `GUEST_ORIG`, an APC,
the scripted console -- must not hold a lock or an owning object across the
call.

## Threads

Each guest thread is a detached host thread with its own guest stack (at least
512 KB), thread block and `PPCContext` (`threads.cpp`).

- `ExCreateThread` enters XAPI's thread-startup shim (its fourth argument) with
  the routine and context as arguments, not the routine itself: the shim
  installs the per-thread state the CRT and zlib allocate from.
- A thread created suspended waits on a resume gate. `NtResumeThread` opens it
  by handle, `KeResumeThread` by thread object (XAudio2 starts its mixing
  thread that way). `NtSuspendThread` reports success without suspending.
- A thread is a dispatcher object, signalled when it exits.

### The Switch's cores

An application has cores 0 to 2, and core 3, the system's, where its NPDM
allows it (`MW2_CPU_CORES`, [fourth-core.md](fourth-core.md); the log's `switch:
the process may run on cores` line).
Horizon runs, on each core, the highest priority thread whose turn it is there
and keeps it until it waits: there is no time slice but at the lowest
priority. A thread that is ready and not running moves to another core of its
mask only when that core has nothing to run, or when a thread of its own
priority or lower yields there. So what a thread may run on, and above whom, is
most of what the runtime decides (`switch/platform_switch.cpp`):

| Threads | Priority | Cores |
|---|---|---|
| The ring consumer | 0x2C | 2 alone |
| The recorder, the texture readers | 0x2C | 0, 1, 3 |
| The presenter, the blank's thread, the heartbeat | 0x2C | all |
| The sound's: the mixer's worker, XAudio2's threads, any thread that kicks the XMA decoder, any the title raises to time critical | 0x2A | 0, 1, 3 |
| The title's main thread and its threads on the console's processors 0, 3, 5 (Advanced Warfare: Backend on 3, Server on 5) | 0x2E, 0x2D where the title asks for more than normal | 0, 1, 3 |
| The title's threads on processors 1, 2, 4 (its three job workers) | 0x2E | all |
| The shader and pipeline compilers | 0x30, the optimiser 0x3B | all |

The title's own polls are yields (`KeDelayExecutionThread` with no interval,
`kernel/misc.cpp`), and a wait with a time is a sleep of that time, so a thread
with nothing to do leaves its core.

What the cores then do is in the log, with `MW2_REPORT` and `MW2_HEARTBEAT`: a
`cores:` line a heartbeat with each core's idle share, each registered thread's
share of a core and its priority, the sum of the threads the process made that
nobody registered (the driver's, the network's, the timers': every
`threadCreate` is counted), and what went to other programs; the title's own
names for its threads are in it (`Server, guest thread 18`). Where the kernel
keeps a thread's time by core the shares are also given core by core, which
says where the other programs run (Atmosphère's kernel answers nothing for
one core, and the brackets are then left out). The thread that asks goes to
each core in turn for it, since the kernel tells a core's idle time only to a
thread on that core. `MW2_REPORT_EVERY` adds every thread's cores to its
`cpu:` lines.

**What it said on the console** (4 December 2026, Ascend with six bots at the
console's own clocks, `perf/pp1_aw.log` of that day's second slot): in play
every core is 95 to 99% busy, the ring consumer's too. The game's threads take
3.0 to 3.4 cores -- the main thread 55 to 68% of one, the Server 51 to 61, the
ring consumer 35 to 76, the title's sound thread 24 to 82 (37 on average, at
the sound's priority), its three workers 54 between them, the back end 18 to
22, the recorder 9 to 12, its database thread 2 to 23 -- and other programs
0.55 to 0.68 of a core, as much at the menu as in a match (with no game
running the system took 0.14, by a probe of 30 November). So a frame that
waits for neither the graphics chip nor the renderer's thread, which is half
of that match's seconds, waits for a core: the title's threads ask for more
than the cores have left. Two things follow. Placement has nothing to give
(a build that let those threads onto the consumer's core while it waits
measured inside the spread of the launches without it; that core idles only
4 to 7% of a match). And what gives a
frame is processor time taken off any thread: the renderer's cuts of a draw
(`MW2_DRAW_CUTS`: 1.9 ms a frame off the consumer and 1.1 frames a second in
one run, the two in turn), the sound, and whatever the other programs are.

The sound thread's share is the XMA decoder's: it runs on the thread that
kicks it, and FFmpeg's decoder is built as portable C here
(`third_party/ffmpeg-xenia`). A PC plays the same match's sound in 9 µs a
frame of 512 samples with its own vector code, 860 frames a second on 60
contexts; a codec is opened anew 3 times a second (a context's next voice at
another rate or channel count), 0.27 ms each there, which is a tenth of the
decoding. The log's `xma:` line at the end of a run now says both times.

On a PC the same match shows whose the rest of the work is (each thread's
stack sampled from outside the game, 4 December 2026): of the time the
title's threads are at work, 94% is in the game's own recompiled code (92 to
99% a thread: the Server most, then the main thread, the workers and the back
end) and 6% in the runtime's kernel calls, its locks and the system. They
read 91 to 93% busy there only because a wait of under a millisecond spins
on a PC, which the Switch's does not.

## Objects and waits

`objects.*` is one object table for handles and guest objects, as the console
keeps it. `Nt*` calls name an object by handle and `Ke*` calls by the address
of its dispatcher header in guest memory; a header names its object by holding
the handle and a signature in its wait list. A header the title initialises
inline, with no kernel call, is taken up as a new object with the type and
signal state it holds, so a synchronization event made that way still
auto-resets.

Waits follow NT's dispatcher: one lock guards every object's state, a wait on
several objects (wait-any or wait-all) is satisfied atomically, and a waiting
thread sleeps until something it waits on is signalled. Timeouts follow NT's
convention: null waits forever, negative is relative, positive is an absolute
system time. Waiting on something that is not a dispatcher object (a file) is
always satisfied.

On the Switch that lock is not Horizon's mutex. Horizon hands a mutex that is
let go to the first thread waiting for it, and every other thread waits until
that one has a core, which with the title's threads keeping all four busy took
0.8 ms a time: in the campaign opening's play 88% of the waits found the lock
held, 2.5 to 2.9 s a second of threads' time between them. The lock there
(`kernel::DispatcherMutex`) goes to whichever thread takes it first once it is
free: one that finds it held looks again up to 2,000 times
(`MW2_DISPATCH_SPINS`), then sleeps on the address of its word
(`svcWaitForAddress`), and an unlock with a sleeper wakes one to look again. A
waiting thread sleeps on a word of its own the same way, set by whatever wakes
it under the lock. The waits that found it held fell to 5%, 0.04 s a second;
the title's main thread ran 69% of its core rather than 49%, and the opening
54.8 to 55.3 frames a second rather than 54.1 to 54.3. Setting an event that
is already set takes no lock anywhere: whoever waited when it was set was
woken then.

Critical sections are the console's `RTL_CRITICAL_SECTION` in guest memory,
taken with an atomic on the lock count; only a thread that finds one held
sleeps, on its header as a synchronization event. A spinlock is a guest word
holding its owner's r13. IRQL and critical regions are no-ops.

### APCs and asynchronous reads

User APCs are queued per thread and delivered only when that thread enters an
alertable wait (`Ke/NtWaitFor*`, `KeDelayExecutionThread` with the alertable
flag), which then returns `STATUS_USER_APC`, as NT does. An `NtReadFile` with a
completion routine performs its transfer at delivery time, not at the call: the
title double-buffers on the assumption that a read it issued is still in
flight while it decompresses the other buffer.

### XOVERLAPPED

Asynchronous XAM calls take the console's `XOVERLAPPED`, which is not Win32's:
the result is at +0, the length at +4 and the event to signal at +12.
`kernel::CompleteOverlapped` fills it and signals the event, so a call that
completes inline still looks finished to a caller that polls or waits.

## Files

Guest paths look like `game:\zone\common.ff` or `\Device\Cdrom0\...`
(`files.cpp`). The device prefix is split off and looked up in a mount table:

- A path under a mounted content package (`save0:` and the like, mounted by
  `content.cpp`) resolves under that package's directory and may be created,
  written, truncated and deleted.
- A path under a mounted map pack (`mappack1:`, `dlc1:`) resolves inside the
  player's own package file, read-only ([dlc.md](dlc.md)).
- Everything else resolves under the game root, which is the disc and
  read-only. Truncation depends on the path being writable, not on the
  disposition, so a disc file opened with `FILE_OVERWRITE_IF` is not emptied.

**The disc image under the game folder** (`volume.h`). The game root is a
folder, and may have the disc image laid under it (`MW2_DISC_IMAGE`: a path,
or `fd:<number>` for a file the Android app holds open; the app sets it when
the player plays from the image). A name is looked for in the folder first,
so an update's or a mod's file, the camouflage folder and the executables
are the folder's, and then in the image, whose directory is read once at
start (`launcher/disc.cpp`, the installer's reader: the root and the root's
own folders, which is every file of the three discs, Call of Duty 4's
`highmip\` included). A file in the image is a run of the image's bytes: an
open takes a descriptor of its own on the image where it has a path, so the
system reads ahead for each of the title's files as for a file of its own,
and a read is one `pread` into the bounce buffer. There is no cache but the
system's page cache, which is the same one a copied file is read through.
A map pack is the other kind of volume, an STFS package, whose files are
chains of 4 KB blocks between hash tables; the file layer reads both through
`ReadVolume::Read`. Measured on a Retroid Pocket Flip 2
([android.md](android.md#the-game-files)): a level loads from the image on
the device's storage in the time it takes from copied files, and from a
memory card half a second later on the heaviest level.

**A package inside a disc image.** Advanced Warfare's second disc, the
install disc, holds the two content packages a console copies to its hard
disk (`content\0000000000000000\41560914\00000002\`). A file of a disc image
is one run of its bytes, so a package there is an STFS volume that starts at
an offset of the image: `ReadVolume::OpenPackage(source, offset, size)`, the
same reader with every position counted from there. `MW2_INSTALL_DISC_IMAGE`
(a path or `fd:<number>`, as `MW2_DISC_IMAGE`; the app sets it when the
player plays from the images) names that image, and `content.cpp` mounts the
packages in it after any copied to a `dlc` folder, in the order of their
names. Nothing is copied out
([AW-BRINGUP.md](AW-BRINGUP.md#played-from-the-two-images-25-november-2026)).

Resolution is case-insensitive, one component at a time. Deletion follows NT:
a file marked for deletion goes when its last handle closes. Reads go through a
host buffer and are copied into guest memory, because a system call writing
into a page the GPU watch has made read-only fails instead of faulting (see
[the write watch](#the-fault-handler-and-the-write-watch)).

## Input

`input.cpp` answers `XamInputGetState` from SDL3 gamepads, one per user index.
With the window open, the keyboard also drives the pad: Return is Start, Tab
and Backspace Back, arrows the d-pad, Z/X/C/V are A/B/X/Y, Q/E the bumpers.
Escape is the PC's key: Start in the world, which opens the pause menu, and B
with a menu up, which leaves it. On Windows the
keyboard and mouse are user 0's controller whenever the window exists, pad or
no pad, since the title only listens to a controller that
`XamInputGetCapabilities` says is connected. The packet number
changes only when the state does, since the title reads a new packet as
"something changed". Diagnostic builds add scripted presses and the headless
walker ([switches.md](switches.md)).

### The mouse

Windows only. What the mouse is depends on whether the title has a menu up,
which the first local client's key catchers say (`T_DATA_KeyCatchers` in
`title.h`, bit 0x10; found in the disc's four executables, and "never" in the
update's, where the mouse is always the world's).

**In the world** the mouse turns the view, its left button is the right
trigger, its right button the left one (the sights), its middle one the right
stick's click and a notch of the wheel a tap of Y, the console's one weapon
switch whichever way it turns. While the window has the keyboard it holds
the mouse in SDL's relative mode (`presenter.cpp`): the cursor is hidden and
cannot leave, and the counts are the mouse's own, taken as SDL queues them
from the thread it reads the device on, so neither the screen's edge nor the
desktop's acceleration is in them. Losing the keyboard (`Alt+Tab`) ends
relative mode, which is SDL's rule, and coming back starts it again with the
counts of the time away dropped; `F2` ends it in place and starts it again,
as a click in the window does.

The counts are an angle, as on a PC (`mouse_look.cpp`): 0.022 degrees each
times `MW2_MOUSE_SENSITIVITY`, added to the view's yaw and pitch where the
title works them out -- `AimAssist_UpdateGamePadInput`'s output, which
`CL_GamepadMove` stores as the view's angles -- times the zoom factor the
title keeps for its stick (1 from the hip, less down a sight) and its own
Sensitivity option. Measured in Modern Warfare 3's multiplayer with a
scripted mouse (`turn` in `MW2_INPUT_SCRIPT`, the facing from
`MW2_TRACE_MATCH`): a thousand counts turn 110.0 degrees at the default 5 and
55.0 at 2.5, there and back to the same facing; two hundred counts over two
seconds turn 22.0; three hundred downwards 33.0; a thousand down an ACR's red
dot 40.3 for the hip's 55; and the view stops at 70 up and down, where the
title holds it. The update's executables, where those functions have not
been found, take the mouse as a stick instead: `input.cpp` spreads the counts
over the time since the last read and sets the stick to what turns that far
at the title's turn rates. That is not a mouse -- the same thousand counts
turned 28 degrees, the two hundred 0.3 -- since the title's response curve
and its acceleration of a turn still apply.

**With a menu up** the left button is A, the right one B and the wheel the
d-pad's up and down. In Modern Warfare 3 the mouse also points
(`menu_pointer.cpp`): the window lets it go, the desktop's cursor is shown,
and what is under it has the focus. The menus are the console's and have no
pointer -- the executable keeps a cursor in its menu context that nothing
reads -- so the runtime does what the PC game's `Menu_HandleMouseMove` did
with the pieces that are there: the focused menu's items, each rectangle
through the title's own `ScrPlace_ApplyRect` into the frame's pixels, the
test the d-pad makes of whether an item can be reached, and `Item_SetFocus`
on the first that holds the pointer. That happens when the pointer moves, so
the keys still walk a menu the pointer rests on, and again as the left button
goes down; a click beside every item does nothing, and on a screen with
nothing to choose it is A. A list one item draws (the lobby's players) has no
rows to point at; the wheel goes through it. Modern Warfare 2's menus are not
pointed in: the window keeps the mouse and the buttons and wheel choose.

The scoreboard (Tab, the pad's Back) is a menu to the title and the world to
the mouse: the title goes on taking the controller under it -- the player
walks, jumps and fires -- so the window keeps the mouse, the view turns and
the buttons are the triggers (`menu_pointer::OverWorld`). Treated as a menu
it showed the desktop's cursor over a match with nothing to click and
stopped the view until Tab was pressed again. The Tab of `Alt+Tab` is not
Back: the window sees it go down before the desktop takes the keyboard, and
the scoreboard was up on coming back.

Checked with a real mouse through `SendInput` on Windows 11, window and
fullscreen: the cursor hidden and kept to one pixel in the world; a thousand
counts 110.0 degrees, three hundred down 33.0, two hundred in one report or
in two hundred 22.0; `Alt+Tab` away, the mouse moved, and back, the same
facing; the pause menu's items picked by clicks.

A button belongs to the world or to the menu by where it went down, and is
let go when that changes under it: the click on Resume is not a shot, the
Escape that opened the pause menu not the B that closes it.

## Networking

`net.cpp` implements XNet and Winsock. Every call answers definitively, since
the title spins on "pending" answers (single player polls
`XNetGetTitleXnAddr`). The Ethernet link is reported down in the campaign and
up in the multiplayer, which refuses to start a match without one
(`MW2_NET_LINK` overrides). With an online service built in, the title's
sockets and addresses go through it; see [multiplayer.md](multiplayer.md).

## The fault handler and the write watch

`crash.cpp` installs signal handlers on Linux and a vectored exception handler
on Windows. A fault is offered in turn to:

1. the `MW2_WATCH` write watchpoint (diagnostic builds, Linux only);
2. the GPU's write watch (`gpu/memory_watch.*`);
3. on Windows, the first-touch commit of a reserved page.

What is left is a real fault. The report gives the guest address, what region
it is in (null page, function table slot, image, past the top of the space),
and a backtrace. The recompiled functions are ordinary `sub_XXXXXXXX` symbols
(exported on Linux, and only they: `runtime/exports.list`), so the host
backtrace is the guest call stack; runtime frames print as `mw2-sp(+offset)`; on Windows frames are printed as `exe+offset` for `llvm-symbolizer`. A
`SIGTRAP` is a guest trap instruction, which IW4 uses for its asserts. A
`SIGFPE` is an integer divide by zero whose guarding trap the recompiler drops.
An indirect call to an address outside the code section is reported, and ends
the process, instead of reading past the function table
([security.md](security.md)). With `MW2_TRACE_INDIRECT` (on by default), so is
one to an address inside it with no recompiled function, instead of jumping to
null.

**The write watch** tells the GPU side which pages of physical memory the
title has written. A page the GPU reads from is made read-only in both windows;
the first write faults once, marks the page written and makes it writable
again. It keeps a shadow copy of physical memory that draws read vertex data
from, and tells the texture cache when a texture's pages change
([rendering.md](rendering.md), [textures.md](textures.md)). Because the kernel
fails, rather than faults, a system call that writes into a read-only page,
nothing may have the host kernel write straight into guest memory: file reads
and received packets are copied in from a buffer of the runtime's own.

## Hooking guest functions

`title.h` names every guest function and global the runtime hooks or reads,
once for each executable, since the campaign and the multiplayer are the same
engine built twice with every function somewhere else. XenonRecomp emits each
function as a weak `sub_XXXXXXXX` that calls `__imp__sub_XXXXXXXX`;
`GUEST_HOOK(T_x)` defines a strong `sub_` in its place, and `GUEST_ORIG(T_x)`
calls the original. The hooks cover D3D9's present and command-buffer paths,
the engine's print, error and console paths, the job system's spin waits, and
the memcard setup.

Stores the recompiler marks as hardware-register writes (a store followed by
`eieio`) go through `PPC_MM_STORE_U32` from `mmio_hook.h`, force-included into
the recompiled code. The store still lands in memory; stores into the XMA
window at `0x7FEA0000` are also passed to the decoder ([audio.md](audio.md)).

## Platform layer

`platform.*` holds what Linux and Windows spell differently: the timer
resolution (Windows is asked for 1 ms sleeps, since the title paces itself with
short sleeps), attaching a release build to the terminal it was started from,
thread ids, names and priorities, backtraces, and loading shared libraries. It
also supplies `roundevenf`, which the UCRT lacks. The other platform
differences are in the places that cannot go through it: guest memory, the
fault handler, sockets (`net.cpp`, `online/`) and the Steam client's ABI.

### The Switch's heap

On the Switch everything is one heap: the guest's memory, the driver's device
memory, the frame arena, thread stacks and every small allocation come from
newlib's malloc over the 3.2 GB the process is given at its start. One malloc
for both the large pieces and the small ones is what an evening of maps wore
out. A census of it (`MW2_HEAP_CENSUS=1`, which records every live allocation
with its owner and walks malloc's chunks 75 s into each level) showed, five
maps into one launch from a warm cache with the old heap (3 Dec 2026):

- 217 to 254 MB free at every level, in 46,000 to 64,000 pieces, the largest
  0.4, 0.7, 1.3, 16 and 16 MB. Every 64 MB piece the texture cache was shown
  came from the top of the heap malloc had never reached, and that went from
  454 MB to 261 over the five levels; the session of the night before had none
  left at its fourth level, and 99 texture uploads found no room with 400 MB
  free.
- In the 4 MB windows that were half free or more, what stood in use was the
  shaders' (41 to 57 MB in 18,000 to 23,000 pieces), then textures' records
  (16 to 20 MB) and the title's (3 to 7 MB). The first load of a level let go
  of 3,946 shaders compiled at the menu and never drawn with and the heap went
  from 654 to 930 MB free: 70 KB each, our SPIR-V and the driver's copy of it
  in the module, with what stays of every shader -- the driver's entries for
  it in the pipeline cache -- allocated between them.

Two changes follow from it.

**Large pieces have a zone of their own** (`runtime/switch/heap_zone.h`,
`heap_switch.cpp`). newlib's `_malloc_r` family is wrapped at the link. A piece
of 1 MB or more -- the driver's device memory, a thread's stack, the guest's
2 MB chunks, a texture read into memory, the copy the pipeline cache is saved
from -- comes from the heap's end downwards, in whole 64 KB granules with
nothing of the allocator's inside them. The smallest free run that fits takes
it, a run given back is one with its free neighbours at once, and the lowest
free granules go back to the gap. Everything smaller comes from malloc as
before, which ends where the zone begins (`fake_heap_end`, which newlib's sbrk
asks at every call). So a small allocation can never stand between two large
ones, and a 16 MB block's hole is the next block's place; malloc's memalign,
which asks for the size and the alignment together, could not even reuse that
hole. When the zone has no room a large piece is malloc's after all, and when
malloc has none a small one takes a granule of the zone; the half-minute
`heap: the zone of large pieces ...` line counts both. With the zone and
nothing else changed, the same five maps: malloc's part 509 to 546 MB (2,767
to 2,960 before, the large pieces in it), 354 to 503 MB between the two at
every census, at most 59 MB free inside the zone, a 64 MB piece to be had
throughout. `MW2_HEAP_ZONE=0` is the heap as it was. The rules run on a PC
(`tests/heap_zone_test.cpp`); the Switch 2 has libounce's malloc and is left
alone.

Two things read the heap without knowing of the zone. `horizon::HeapFree` adds
what is free inside it. Mesa's `os_get_available_system_memory` (newlib's
`fake_heap_start`, `fake_heap_end` and `mallinfo`) gives malloc's free pieces
and the gap, without what is free inside the zone: only
`VK_EXT_memory_budget` and the device's memory info ask it, no allocation is
decided by it, and the runtime never asks.

**A shader waiting for a draw no longer holds its module**
([rendering.md](rendering.md)): `vk::shaders::Build` gives the SPIR-V back
once the module is made, and on the Switch destroys the module once the
stage's library is compiled, since a pipeline is linked from libraries and
nothing reads the module again. The same five maps with both changes: the
heap had 941 MB free when the first level began to load, not 654; letting go
of the menu's 3,466 undrawn shaders gave back 24 MB, not 276 (7 KB each
against 70), so there is no hole to leave; the shaders' own held 74 to 132 MB
across the five levels against 159 to 258; malloc's part was 329 to 379 MB
with 59 to 81 MB of it free and no 4 MB window of it half empty at the first
two levels (58 and 56 before); 529 to 668 MB lay between it and the zone at
every census.

Open, and as they were before the zone (3 Dec 2026):

- A shader whose library the driver could not compile for want of memory
  stays unusable until the game is started again, and so does every pipeline
  made of it; no line says a library failed. A session that ran out before
  these changes had 94 pipelines refused that way and none rescued by
  compiling the pair whole. The Switch's other shaders are now libraries
  alone, so `BuildPipeline` refuses such a pair without asking the driver.
- The campaign started from a multiplayer session's 105 MB pipeline cache
  took 106 s to its first frame, 100 of them in the warm-up with one read of
  the SD card a library; from its own cache it takes 10. Seen on the build
  before as well (72 s).
- The desktop `launcher` target does not build: `pipeline.cpp` includes
  `bc_decoder.h`, whose `gpu/texture.h` is not on that target's include path.
  Its objects that this work touched (`launcher/precompile.cpp`,
  `shader_build.cpp`) compile.

### How the Switch's runtime is compiled

The recompiled code is clang's, a static library built by `switch/build_ppc.sh`.
Everything else the program is made of -- the runtime, the renderer, the XMA
decoder -- is devkitA64's GCC 15.2 at `-g -O2 -fno-omit-frame-pointer`, file by
file, with no link-time optimisation and no profile. The frame pointer is there
for the crash report and what stands in for a debugger on a console: the exit
report (`aw_nx_report_exit`), the hang dump's thread stacks and the backtraces
(`runtime/switch/crash_switch.cpp`, `platform_switch.cpp`) and the driver's
device-lost line (`nvk_log_switch.cpp`) all walk the chain of frame records, as
the profile's call stacks do, so it stays whatever else changes; `-g` costs
nothing in the code.

Three build options of `switch/CMakeLists.txt`, off by default, each a build of
its own to compare on a console. Each can be given as `-D<name>=...` when the
build folder is configured, or as an environment variable of the same name
(`AW_NX_RUNTIME_O3=1 bash switch/build.sh`; `build.sh` configures once, so a
folder made without it stays as it was):

- `AW_NX_RUNTIME_O3=ON` takes `-O3` for the files the console's profile of a six-bot
  match names (the renderer's draw, arena, resolve, frame and pipeline files,
  the texture cache, the recorder, the command processor, the memory watch,
  the kernel's object waits and critical sections, the XMA decoder's
  `xma.cpp`, the mixer's audio files, and FFmpeg's `wmaprodec.c`, `wma.c`,
  `vlc.c`, the transforms and the float DSP). It adds 112 to 114 KB of code to
  a program of 38 to 41 MB, since most of the code is the recompiled guest's,
  which these options do not touch.
- `AW_NX_RUNTIME_LTO=ON` adds link-time optimisation across the runtime and
  the decoder (`-flto`, partitions bounded by `AW_NX_LTO_JOBS`, 4 by default,
  the memory the link takes with it); the programs come out 120 to 150 KB
  smaller than without it. The `__wrap_` functions the link's `--wrap` options
  rename calls to are named to the link with `--undefined`, so that LTO keeps
  them (it keeps all of them, and the wrapped `memalign` call lands on its
  wrapper in the linked program).
- `AW_NX_RUNTIME_PGO=generate` instruments the O3 list's files with GCC's
  profile counters (no value profiling: devkitA64's libgcov keeps the
  indirect-call profiler's variables thread-local through `tpidr_el0`, which
  Horizon's threads do not set), links `libgcov`, and the program writes its
  counters to `sdmc:/aw-nx/pgo/` when the process ends through `exit()`.
  `AW_NX_RUNTIME_PGO=use AW_NX_PGO_DIR=<the folder copied back>` builds
  with them (`-fprofile-partial-training`, `-fprofile-correction`). A counter
  file's name is the object's path under the build folder with `#` for `/`,
  and that path holds the source's whole path, so the `use` build must be of
  the same checkout at the same path as the training build; the configure
  step says which of the O3 list's files have no profile in the folder (the
  compile itself stays silent about that, by `-Wno-missing-profile`) and stops
  when it has none. The training run is a console's; it has not been made, and
  whether the program's close from HOME reaches `exit()` in time to write the
  counters is not known.

The flags and the lessons about the counters are the Black Ops II port's
(`bo2-360-nx`, `app/CMakeLists.txt`, `app/build_switch.sh`).
