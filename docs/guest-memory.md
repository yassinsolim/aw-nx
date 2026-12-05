# How the recompiled code reaches guest memory

Every load and store of the title's code is a macro in the recompiled
sources: `PPC_LOAD_U32`, `PPC_STORE_U16` and their kind, with the vector
stores, the reservation stores and `dcbz` as `PPC_STORE_V128`, `PPC_CAS_U32`
and `PPC_ZERO` once `switch/mark_stores.sh` has been through a tree, and the
ones at an offset from the stack pointer as `PPC_SP_LOAD_*` and
`PPC_SP_STORE_*`. What the macros are is `runtime/mmio_hook.h`'s to say: the
header is put in front of every recompiled file by the compiler's
`-include`, and the recompiler's own `ppc_context.h` only defines what that
header left undefined.

The form is a choice of the library's build, so two programs can be held
against each other on a console. None of the choices below is taken unless
asked for, and without them the library is byte for byte what it was (the
219 objects of title update 17's library were compared).

| Definition | What it changes | Section |
| --- | --- | --- |
| `MW2_STACK_UNMARKED` | the Switch: a store through the stack pointer no longer clears its page's byte of the memory watch | [The stack's stores](#the-stacks-stores) |
| `MW2_PLAIN_MEMORY` | the loads, and the stores that mark nothing, are not volatile; the compiler takes guest memory as it is at every label, call and ordering instruction | [Volatile, and what a plain load keeps](#volatile-and-what-a-plain-load-keeps) |

**Building a form.** The definitions are the compiler's, and the library's
build gives them when asked (`switch/ppc/CMakeLists.txt`:
`AW_NX_STACK_UNMARKED`, `AW_NX_PLAIN_MEMORY`, both off); the program is
linked with that library:

```sh
cmake -S switch/ppc -B out/switch-ppc-awmp17-stack -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=switch/cmake/switch-clang.cmake -DAW_NX_TITLE=awmp17 \
    -DAW_NX_STACK_UNMARKED=ON
cmake --build out/switch-ppc-awmp17-stack -j 6
cmake -S switch -B out/switch-awmp17-stack -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake -DAW_NX_TITLE=awmp17 \
    -DAW_NX_PPC_LIBRARY=$PWD/out/switch-ppc-awmp17-stack/libppc_awmp17.a
```

A build that asks for a form and would not be given it stops rather than
make the usual library under another name: at the configuration when
`runtime/mmio_hook.h` does not know of the form asked for, or when the tree
has not been through this checkout's `switch/mark_stores.sh` (its library
could not say which form it is); and at the first file when the form the
header gives is not the one asked for (`MW2_PPC_FORM_ASKED`). The stack's
definition given as `CXXFLAGS` makes the same library, byte for byte, without
those checks; plain memory's alone makes the form without the compiler option
its build option adds ([the limit](#volatile-and-what-a-plain-load-keeps)
below), which is right and slower.

**Which form a program is.** The library carries it
(`mw2_ppc_stores_marked`, written into the tree by `mark_stores.sh` as the
value of `MW2_PPC_MEMORY_FORM`), and the log says it where the memory watch
starts:

```
gpu: guest memory watched by the guest's own stores (the recompiled code: stack stores unmarked, loads and stores volatile, lwsync dmb ish)
```

`tests/guest_form_test.cpp` compiles one tree of hand-written code, in the
form the recompiler writes, once for every form, and holds what each leaves
in the registers, in memory and in the watch's bytes against the others;
`tests/guest_form_passes_test.py` holds `mark_stores.sh` to that tree.

## The stores and the Switch's memory watch

Horizon gives a process no way to make the views of guest memory read-only,
so on the Switch the renderer cannot learn of a write by a fault, as it does
elsewhere. The stores say so themselves: each one, after its data, clears the
byte of `mw2_dirty` for the 4 KB page it wrote (two instructions), and the
watch arms a page by setting its byte (`runtime/gpu/memory_watch.cpp`).

What reads those bytes is one function, `WrittenInTable`, for one range of
pages: the physical bank, 0xA0000000 to 0xC0000000, and its second window
at 0xC0000000 to 0xE0000000. Everything that asks the watch asks by an offset
into the bank (`Pages` refuses a range that ends beyond it):

| Reader | What it keeps while the pages read unwritten |
| --- | --- |
| `gpu/vulkan/texture_cache.cpp` | a texture's upload: its base and its mips are read again only when a page of theirs was written |
| `gpu/vulkan/renderer_arena.cpp` | the vertex and index windows: the copy of a range on the graphics chip |
| `gpu/command_processor.cpp` | a shader's microcode as it was loaded |

The runtime's own writes into the bank (a resolve or a memexport's
destination, a file read, a moved image, a word the command processor
writes, `RtlFillMemoryUlong`) mark
the same bytes through `gpu::watch::WillWrite` and `Wrote`. `MW2_WATCH=0`
trusts no byte and hashes every read; `MW2_WATCH_AGE=<frames>` lets every
page go once in so many frames (512), since the processor may let a store's
mark be seen before its data, and no write of the runtime's that forgot to
say so can be ruled out.

### The stack's stores

A store through the guest's stack pointer clears a byte that nothing reads,
because no guest stack is in the bank:

- **Every stack is the runtime's.** A thread's is made by
  `kernel::AllocateGuest` (`kernel/threads.cpp`, and the same call for the
  first thread in `main.cpp`, the DPC thread, XAM's tasks, the audio
  callback's and the graphics interrupt's), and that heap ends where the bank
  begins (`guest_memory.h`: `kHeapEnd` and `kPhysicalBase` are both
  0xA0000000). The three executables import nothing that makes a stack or
  switches to one.
- **The code moves `r1` only relative to itself.** Every assignment of `r1`
  in the three trees is one of these (counts: campaign, multiplayer, title
  update 17):

  | Form | | | |
  | --- | ---: | ---: | ---: |
  | `stwu r1,-N(r1)`: down by the frame's size | 20,643 | 21,401 | 22,387 |
  | `addi r1,r1,N`: back up | 27,507 | 29,336 | 22,130 |
  | `stwux r1,r1,r12`: `alloca` | 25 | 23 | 24 |
  | `lwz r1,0(r1)`: the frame's chain | 97 | 100 | 97 |
  | `addi r1,r31,N`: from the frame pointer, which in each of those functions is set once, from `r1` | 455 | 551 | 560 |
  | `ld r1,N(rX)`: a saved context put back (two functions) | 2 | 2 | 2 |

  The last two functions restore every register from a record that an
  earlier capture filled, so `r1` gets a value it had.
- **What counts as a stack store** is an address written as an offset from
  `r1` (`PPC_SP_STORE_*`), and the frame's chain that `stwu r1` writes at the
  new `r1`, which `mark_stores.sh` gives the same name. An index register
  added to `r1` is a frame offset too large for the instruction, loaded as a
  constant just before (1, 26 and 1 accesses; none is a variable). Everything
  else keeps its mark: a store through a frame pointer or through a pointer
  to a local, a vector store, `r1`'s value written elsewhere, an address in
  which `r1` is the second term.

So with `MW2_STACK_UNMARKED` those stores write their data and nothing more.

| | Campaign | Multiplayer | Title update 17 |
| --- | ---: | ---: | ---: |
| Stores in the code | 195,086 | 231,312 | 219,064 |
| Stack stores at an offset from `r1` | 60,448 | 72,689 | 70,937 |
| The frame's chain | 20,663 | 21,419 | 22,406 |
| Together | 81,111 (42%) | 94,108 (41%) | 93,343 (43%) |

Title update 17's library is 4.0% smaller for it (21,193,128 bytes of code
to 20,344,060).

**How much of the time.** No counting build was run for this (it needs the
game drawing, and a PC has no marks to count: there the watch is the
system's); the console's own profile answers it: a match on
Ascend with bots at the console's clocks, 14,965 samples a thread over 220 s
of play on 4 December (`pq1`), read against a build of the same library
with line tables, which puts every store's mark at the source line it came
from (every sampled mark was found at the same place in the rebuilt code).
Of the 57,039 samples in the title's code, 2,023 are at a mark and 1,677 on
the instruction after one: 3.5 to 6.5% of the time in the title's code is
the watch's marks. 31% of those samples are stack stores' (1,154 of 3,700),
fewer than their share of the code: a frame's bytes are in the cache, a heap
page's often are not.

| Thread | In the title's code | Marks, of that | The stack's marks, of the thread's time |
| --- | ---: | ---: | ---: |
| Server | 86% | 5.6% | up to 2.4% |
| Main | 79% | 6.8% | up to 1.8% |
| Backend | 38% | 9.5% | up to 1.2% |
| Worker 0, Worker 1 | 43%, 46% | 6.2%, 6.8% | up to 0.9%, 1.0% |

"Up to": the sample after a mark may be the next instruction's own. So one
to two percent of the two busiest threads, and the code they run is smaller.

## Volatile, and what a plain load keeps

### What volatile gives today

The recompiler's macros make every scalar load and store volatile. To the
compiler that is: each one is made exactly once, in the width written and in
the order written with respect to every other; none is merged with another,
dropped, split, moved out of a loop or moved across a neighbour. (Never
volatile, today as before: the vector loads and stores, the load of `lwarx`,
the compare-and-swap of `stwcx.`, `dcbz`.) What the port leans on:

1. **Other threads.** Guest threads are host threads on three or four cores,
   and the runtime's own threads (the command processor, sound, file reads)
   write guest memory too. A loop that waits for a flag reads it each time
   round; a load after a call sees what the call, or anyone meanwhile, wrote.
2. **Order between threads** where the title asks for it: the code has
   `lwsync`, `sync` and `eieio` where one thread's accesses must reach
   another in order (below). Elsewhere the console promised none: PowerPC
   may let two stores to different addresses be seen in either order, and
   two loads likewise, exactly as the Switch's processor may.
3. **`setjmp` and `longjmp`**, which the recompiler turns into the host's:
   memory written before the `longjmp` is in memory when `setjmp` returns
   again.
4. **Hardware registers.** A store followed by `eieio` is
   `PPC_MM_STORE_U32`: it lands in memory, and the XMA decoder's are told to
   the runtime as commands. Ten accesses in an executable are at a constant
   address of the registers (six stores, four loads); here they are memory,
   and reading one changes nothing.
5. **What the runtime writes behind the code's back** happens in a call the
   guest's thread makes, or on another thread. Nothing writes guest memory
   from a signal on the Switch, where no page of it is ever protected.
6. **The memory watch**: a store's data is written before its mark.

### What the plain form keeps

With `MW2_PLAIN_MEMORY` a load is an ordinary one, through a type that may
alias every other at any alignment (the guest reads the same bytes in several
widths, and the code is compiled with strict aliasing), and so is a store
that marks nothing. `mark_stores.sh` names the places where the compiler has
to take memory as it is and have its own stores in it; the rule is
[bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx)'s
(`tools/guest_barriers.py`, `app/src/bo2zm_guest_memory.h`), with two
places added:

| Where | Why |
| --- | --- |
| after every label (112,361, 133,347 and 138,022 in the three executables) | every branch target, so every loop goes through one: the trees have no other loop but the recompiler's own `for` of at most 16 bytes, and no `goto` that is not to a label. The wait of point 1 reads its flag each time round |
| after every `sync`, `lwsync`, `eieio`, `isync`, `db16cyc` (421, 538 and 544) | nothing is merged or moved across the place where the title asked for order (point 2), on a host whose barrier is no instruction too |
| at every function's start (added) | a function that calls itself as its last act can be made a loop by the compiler, with no label in it |
| before the context is saved for `setjmp` (added; 29, 24 and 29) | below |
| every call and return | the compiler's own rule: it cannot see into them |

Between two such places the compiler may read once what the code reads
twice, take a store's value for the load after it, or leave out a store the
next one overwrites. Each is what the thread would have seen had no other
thread's store landed in between, which no thread can rule out; none can
turn a wait into a loop that never ends, since every loop has a barrier.
What is given up is the exact count, width and order of the accesses inside
one such stretch, which only a device that acts on being read could tell.

What stays as it was:

- **A store that marks stays volatile**, data then mark (point 6). So on the
  Switch the plain stores are the stack's, in a build that also has
  `MW2_STACK_UNMARKED`; elsewhere every store is plain.
- **A hardware register's store** is volatile in every form (point 4).
- **`lwarx` and `stwcx.`** are untouched. A reservation's load may now take
  the value of a plain load just before it; the compare-and-swap then fails
  if memory has moved on, and the retry is through a label.
- **The bank's two windows.** Two addresses of one byte, 0x20000000 apart,
  can never be an offset from one register (an offset is 16 bits), and no
  access at a constant address is in the bank in any of the three trees (a
  scan: 41,739 to 55,676 are in the image, 10 at the registers). So the
  compiler can prove no two bank addresses different, and keeps their order.

**The context and the barrier.** The barrier is an empty assembly statement
that may read and write all memory. clang takes that to include the context
(every call is handed it), and would write the guest's registers out and
read them back at every label. So in this form the context's parameter is
declared `noescape` (`PPC_CONTEXT_ATTRIBUTE`, which `mark_stores.sh` makes
the tree's `ppc_context.h` take, in the declarations and in the type of an
indirect call): nothing the code calls keeps the context's address, and none
of the runtime's functions does. Three other barriers were tried and
refused: bo2-360-nx's memory operand over the whole guest space is what GCC
wants, and to clang 18 the same as "all memory"; a signal fence
(`__atomic_signal_fence`) is no barrier at all there, a load is moved out of
a loop over it; and handing the base through an opaque statement at each
label makes every guest store a possible store to the context.

**The limit.** clang decides that nothing keeps the context's address by
following every use of it, and stops after 100 (its capture tracking;
`-capture-tracking-max-uses-to-explore`). A function that reads and writes
the context more often than that, which is every large one, it takes for one
that may have given the address away, and each barrier then writes the
guest's registers out and reads them back. The form was first built that way
and was worse than it looked: 4,998 functions larger than with volatile loads,
the title's stream decoder among them (142 accesses of the context where the
volatile form has 65), which on a PC took 7% longer for the same fastfiles
(2.96 against 2.76 ms a megabyte, two runs each).
So the library's build raises the limit for this form
(`switch/ppc/CMakeLists.txt`: `-mllvm
-capture-tracking-max-uses-to-explore=1000000`; the decoder is then 721
instructions against the volatile form's 733, with the same 65, and on a PC
takes the volatile form's time or less: 3.50 against 3.91 and 3.62 against
3.61 ms a megabyte in two pairs of runs on a busier PC), and a
compiler that does not know the option stops the build. The checks compile
their plain forms the same way, and two of their functions are large enough
to be on the far side of the limit, which the others are not: one loops,
calls, and reads what the call left in the context; the other comes back from
a `longjmp` with sixteen registers to be what they were at `setjmp` (48
checks fail in the plain forms when its `PPC_GUEST_SETJMP()` is taken out).

**In the whole game, on a PC.** The Windows build takes the same definition.
There the watch is the system's and the processor orders memory by itself,
so this says nothing about a store's mark or about `lwsync`: it is the
loads, the stores and the barriers in all of the title's code. The volatile
program and the plain one were run through the same scripts: a private match
with six bots on Ascend for two and a half minutes; the same match left by a
`disconnect`, which goes through the title's error path (`Com_Error`, a
`longjmp`) back to the lobby, with frames going on; and the campaign's first
level, then a change of level by the title's console, each to its first
checkpoint (four runs of the volatile program, five of the plain one). Every
run ends by itself with both levels loaded, neither program has an error or
a crash, and no kind of log line is the plain program's alone but reports of
timing. In one of the plain program's campaign runs the window took no
frame after the 3,471st (`vulkan: the window took no frame in 250 ms`, with
other programs busy on the PC) and the title went on at 32 frames a second
through both levels to its end: the renderer finished every frame and the
window's thread waited for the next one, both of them the runtime's own; it
did not come again in two more runs. That run aside, the campaign's runs are
like for like (a console command starts the level): 60 frames a second, 776
to 795 draws a frame in the first level and 1,774 to 1,777 in the second in
both, 5.6 to 7.3 s from a level's start to its checkpoint in either. The
matches are not, frame by frame: the menus come 4 to 47 s into a run (the
renderer's start-up; short runs of either program spread as widely), and
from there every run has the same sequence, 24 to 26 s to the lobby and 30
to 31 s more to the level.

Two kinds of function keep the cost. One calls `setjmp` (above). The other
hands registers by reference to the functions of
`runtime/recomp/ppc_extra_instructions.cpp` (the instructions the recompiler
has no case for: 38 functions of title update 17's), whose parameters carry
no such promise: there the context is taken for given away, and every label
costs what it did.

**`setjmp`.** The checks found what `noescape` breaks: `setjmp` is the one
call that is not given the context and yet returns with it changed, since
its second return follows everything that ran up to the `longjmp`. clang 18
took the copy that puts the saved context back for a copy that changes
nothing and left it out (the checks' `setjmp` case, with the stack's stores
plain: the registers after the `longjmp` were the ones before it). So the
context's address is handed to a barrier before it is saved
(`PPC_GUEST_SETJMP()`), and in those functions the context is what it is
without `noescape`. They stay plain otherwise: both are calls.

**A tree the script has not been through does not build in this form**: a
plain load compiles only in a function that has its `PPC_GUEST_ENTRY()`.

### What it is worth

bo2-360-nx's notes give code 7 to 8% smaller and 6 to 9% less of its server
thread's time. Here the compiler cannot tell two guest addresses apart
unless they are the same expression (an address is a 32-bit sum that may
wrap, added to the base), so every store ends what it knows of every load,
and so does a store's mark. Title update 17's library, in bytes of code, and
the functions the console's profile (`pq1`) spends its time in:

| Form | Library | | The 50 functions with 48% of the samples | The 200 with 70% |
| --- | ---: | ---: | ---: | ---: |
| volatile, every store marked | 21,193,128 | | 172,064 | 422,632 |
| `MW2_STACK_UNMARKED` | 20,344,060 | -4.0% | -2.4% | -2.2% |
| `MW2_PLAIN_MEMORY` | 20,753,800 | -2.1% | -11.9% | -5.9% |
| both | 19,853,936 | -6.3% | -14.2% | -8.3% |

The other two libraries move the same way (bytes of code: volatile, then
the stack's stores unmarked, plain memory, both): title update 0's
multiplayer 22,304,000, 21,461,128 (-3.8%), 21,795,988 (-2.3%) and
20,891,832 (-6.3%); the campaign 19,558,608, 18,821,484 (-3.8%),
19,095,104 (-2.4%) and 18,312,760 (-6.4%).

(With the limit as clang has it, title update 17's with plain memory was
21,000,972, -0.9%, -10.4%
and -4.1%.) In those functions, each one's instructions and its loads and
stores counted against the volatile form's, and the mean taken by the
functions' samples: what their time would be if a function's time went with
its instructions. A guide, not a measure:

| Form | The 50: instructions | loads and stores | The 200: instructions | loads and stores |
| --- | ---: | ---: | ---: | ---: |
| `MW2_STACK_UNMARKED` | -2.1% | -2.9% | -2.3% | -3.2% |
| `MW2_PLAIN_MEMORY` | -6.4% | -8.8% | -5.2% | -7.5% |
| both | -8.3% | -11.8% | -7.4% | -10.8% |
| plain memory with the limit as clang has it | -5.3% | -1.5% | -4.0% | -1.3% |

With plain memory 14,781 of the library's 53,047 functions are smaller and
3,967 larger, by 113,576 bytes in all (25 of them by 400 bytes or more; 205
are in the profile, 6,932 bytes). The gain is where the time is: the busiest
functions read the same fields again and again. (One function of the six
files tried first went from 1,083 instructions to 608, its guest loads from
140 to 32.) Size is not time: whether it is faster is the console's to say,
and it is not taken by default.

## `lwsync`, `sync` and `eieio`

The recompiler's header (`patches/xenonrecomp-mw2.patch`) makes them `dmb
ish`, `dmb ish` and `dmb ishst` on AArch64, and nothing on x86-64. The three
executables have 354, 449 and 453 `lwsync`, 24 `sync` each, 21, 43 and 45
`eieio` and 22 `db16cyc`. bo2-360-nx's generator writes all of them as
nothing (its SDK was written for x86-64, which orders everything but a store
before a load by itself) and keeps only the compiler's barrier.

That is not open to this port. The Switch's processor is as weakly ordered as
the console's: without a barrier it may let two loads be satisfied out of
order and two stores be seen out of order. The title's lock-free code was
written for exactly that, and says where it must not happen:

| Instruction | Orders, on PowerPC | On AArch64 | Kept as |
| --- | --- | --- | --- |
| `lwsync` | a load before a later load or store, a store before a later store; not a store before a later load | `dmb ishld` and `dmb ishst` together are exactly that; `dmb ish` is that and more | `dmb ish` |
| `sync` | everything, a store before a later load too (two threads that each set a flag and then read the other's) | `dmb ish`, the only barrier that does | `dmb ish` |
| `eieio` | a store before a later store, for device and ordinary memory | `dmb ishst` | `dmb ishst` |

A reader that does "load the flag, `lwsync`, load the data" is the case a
dropped `lwsync` breaks first: the second load may be done early, before the
flag's, and see data older than the flag. So `lwsync` stays a barrier, and
there is nothing to win by weakening it: in the console's profile (`pq1`) 30
of the 57,039 samples in the title's code are at a `dmb ish` or just after
one, 0.05%, at most 0.06% of any thread's time, and none is at an `eieio`'s.
No build option was made for it.

## Coarser stamps instead of a byte a store: a design note

bo2-360-nx has no mark at its stores. Its renderer keeps a stamp for each
4 KB page and one for each 64 KB region (`app/src/bo2zm_page_writes.h`), an
epoch that rises once a frame, and the stamps are set by the code that
writes in bulk and is native there: the title's copy and fill routines, the
asset loader's copies, the vertices of immediate draws, the output of the
CPU skinning hooks, the renderer's memexport. A store nothing hooks is left
to a sampled check in the renderer, which reads a few places of a range and
marks its pages as always changing when one differs.

What it would save here is every mark: 3.5 to 6.5% of the time in the
title's code in the console's profile, of which `MW2_STACK_UNMARKED` takes
the stack's third.

What it would need, and where it can fail:

- **The writers that matter are not hooked here.** Skinning, the dynamic
  vertex buffers and the streamed textures' copies are the title's own
  recompiled code, written with ordinary stores (the native copy,
  `MW2_NATIVE_COPY`, is a hook on `perf-0.4.0`, off). Without their marks
  every such range rests on the sampled check alone.
- **A sample proves a change, never its absence.** A store between the
  sampled places leaves the copy on the graphics chip as it was: a model that
  stays in an old pose, a texture that keeps a level it had, one glyph of a
  font page missing, until the page's turn to be let go (`MW2_WATCH_AGE`).
  Sampling densely enough to be sure is `MW2_WATCH=0`, 14 to 19 ms of a
  match's renderer thread.
- **64 KB regions** make one busy page cost its fifteen neighbours their
  copies; the watch's 4 KB pages were chosen because the title's dynamic
  geometry goes round a ring.

So not a replacement as things are. The order it could be done in: the
native copy and fill on by default and a native skinning path first; then a
PC build that keeps both and counts every range the stamps call unwritten
while a byte says written, over the maps of an evening; only at zero the
marks go. Until then the marks can be made fewer where a store provably
cannot reach the bank, as the stack's were: a store at a constant address in
the image is the next such class (10,854, 19,056 and 18,248 stores, a
twelfth of them; not done here).
