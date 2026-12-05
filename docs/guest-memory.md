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

**Building a form.** The definitions are the compiler's, given as `CXXFLAGS`
when the library's build folder is first configured, and the program is
linked with that library:

```sh
CXXFLAGS="-DMW2_STACK_UNMARKED=1" cmake -S switch/ppc -B out/switch-ppc-awmp17-stack -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=switch/cmake/switch-clang.cmake -DAW_NX_TITLE=awmp17
cmake --build out/switch-ppc-awmp17-stack -j 6
cmake -S switch -B out/switch-awmp17-stack -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake -DAW_NX_TITLE=awmp17 \
    -DAW_NX_PPC_LIBRARY=$PWD/out/switch-ppc-awmp17-stack/libppc_awmp17.a
```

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

**How much of the time.** No counting build could be run for this (it needs
the game drawing), but the console's own profile answers it: a match on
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
