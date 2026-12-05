#pragma once
// Force-included into every recompiled translation unit (see CMakeLists.txt).
//
// The recompiler emits PPC_MM_STORE_* for a store it can tell is aimed at a
// hardware register -- one followed by eieio. In this runtime those registers
// are ordinary memory, so the store still lands there (the title reads some of
// them back), and the XMA decoder's window is additionally reported to the
// runtime: its kick, lock and clear registers are commands, not state, and
// nothing could poll a bit mask for a second write of the same value.
//
// `value` is what the guest's stw would write, i.e. before the byte swap. Only
// 32-bit stores are hooked; the title issues no other width at the window.
#include <cstdint>

extern "C" void mw2_xma_register_store(uint32_t address, uint32_t value);

// How the recompiled code reaches guest memory is a choice of its build. The
// definitions below are given to the compiler of the recompiled code alone
// (the Switch's library: docs/guest-memory.md says how); none is set unless
// asked for, and without them the code is what it was.
//
//   MW2_STACK_UNMARKED   a store through the guest's stack pointer leaves the
//                        Switch's memory watch alone (at the stores, below)
//   MW2_PLAIN_MEMORY     the loads, and the stores that mark nothing, are
//                        not volatile (next)

// Plain memory. The recompiler makes every load and store volatile: each is
// made once, in the width and the order the guest's code has them, whatever
// the compiler could have saved. With MW2_PLAIN_MEMORY a load is an ordinary
// one, through a type that may alias any other (the guest reads the same
// bytes in several widths) at any alignment, and so is a store that is not
// followed by a mark of the memory watch: a stack store of a build with
// MW2_STACK_UNMARKED, and every store off the Switch. A store that marks
// stays volatile, so that its data is still written before its mark.
//
// What the guest needs of volatile is kept by a barrier that mark_stores.sh
// places (after bo2-360-nx's tools/guest_barriers.py, GPL-3.0: THIRD_PARTY.md)
// at the start of every function, after every label -- every branch target,
// so every loop goes through one and a wait on what another thread writes
// reads it again each time round -- and after every sync, lwsync, eieio,
// isync and db16cyc. Between two barriers, calls and returns, the compiler
// may read once what the code reads twice, or take a store's value for the
// load after it: an order of events another thread could have met anyway.
// docs/guest-memory.md goes through what volatile gave and what is kept.
//
// The barrier is an empty assembly statement that may read and write all
// memory. clang takes that to include the context, which every call is given,
// and would write its registers out and read them back at every label; so
// the context's parameter is declared noescape (PPC_CONTEXT_ATTRIBUTE, which
// mark_stores.sh makes the tree's ppc_context.h take): no function keeps its
// address, and what the barrier may touch is then guest memory alone. A
// signal fence (__atomic_signal_fence) is no barrier: clang 18 moves a load
// out of a loop over one.
//
// setjmp is the one call that is not given the context and yet comes back
// with it changed: its second return follows everything that ran up to the
// longjmp. With the context noescape clang 18 took the copy that puts the
// saved context back for one that changes nothing, and left it out (the
// checks' setjmp case, with stack stores plain). So before the context is
// saved for a setjmp its address is handed to the barrier
// (PPC_GUEST_SETJMP(), placed by mark_stores.sh): in such a function the
// context is then what it is without noescape, read again after every call
// and barrier. 29, 24 and 29 places in the three executables.
//
// A load or a store of this form compiles only in a function that has its
// PPC_GUEST_ENTRY(): a tree the script has not been through fails to build
// rather than spin on a flag it read once.
#if defined(MW2_PLAIN_MEMORY)
typedef uint8_t __attribute__((may_alias)) mw2_plain_u8;
typedef uint16_t __attribute__((may_alias, aligned(1))) mw2_plain_u16;
typedef uint32_t __attribute__((may_alias, aligned(1))) mw2_plain_u32;
typedef uint64_t __attribute__((may_alias, aligned(1))) mw2_plain_u64;
#define PPC_GUEST_BARRIER() __asm__ __volatile__("" ::: "memory")
#define PPC_GUEST_ENTRY() enum { mw2_barriers_placed = 1 }; PPC_GUEST_BARRIER()
#define PPC_GUEST_SETJMP() __asm__ __volatile__("" : : "r"(&ctx) : "memory")
#define MW2_PLAIN(bits, ea) (*((void)mw2_barriers_placed, (mw2_plain_u##bits*)(base + (ea))))
#if defined(__clang__)
#define PPC_CONTEXT_ATTRIBUTE __attribute__((noescape))
#endif
#define MW2_FORM_PLAIN 4
#else
#define PPC_GUEST_BARRIER() ((void)0)
#define PPC_GUEST_ENTRY() ((void)0)
#define PPC_GUEST_SETJMP() ((void)0)
#define MW2_FORM_PLAIN 0
#endif
#define MW2_KEPT(bits, ea) (*(volatile uint##bits##_t*)(base + (ea)))

// The Switch 2's one view of the physical bank (guest_memory.h): every guest
// address in the 0xC0000000 window is folded onto the same offset in the
// 0xA0000000 one. The loads and stores below do it with PPC_EA, and the
// addresses XenonRecomp writes as plain expressions -- vector loads and
// stores, lwarx/stwcx., dcbz, setjmp/longjmp -- are made to start from
// PPC_GB by switch/mark_stores.sh, whose operator+ folds the offset added to
// it. Four instructions an access. A stack access (an offset from r1) is left
// alone, as PPC_SP_LOAD_* and PPC_SP_STORE_*: the guest's stacks come from
// its heap, below the bank, and a quarter of all accesses are to them.
// Elsewhere all three are the plain base, and the code is what it was.
#if defined(__SWITCH2__)
#define MW2_APERTURE_FOLD 1
static inline __attribute__((always_inline)) uint32_t mw2_fold(uint32_t ea)
{
    return ea - (uint32_t((ea >> 29) == 6u) << 29);
}
struct mw2_guest_base
{
    uint8_t* at;
    template<class T> uint8_t* operator+(T offset) const { return at + mw2_fold(uint32_t(offset)); }
};
#define PPC_EA(x) mw2_fold(uint32_t(x))
#define PPC_GB (mw2_guest_base{ base })
#if defined(MW2_PLAIN_MEMORY)
#define PPC_SP_LOAD_U8(x) MW2_PLAIN(8, uint32_t(x))
#define PPC_SP_LOAD_U16(x) __builtin_bswap16(MW2_PLAIN(16, uint32_t(x)))
#define PPC_SP_LOAD_U32(x) __builtin_bswap32(MW2_PLAIN(32, uint32_t(x)))
#define PPC_SP_LOAD_U64(x) __builtin_bswap64(MW2_PLAIN(64, uint32_t(x)))
#else
#define PPC_LOAD_U8(x) *(volatile uint8_t*)(base + PPC_EA(x))
#define PPC_LOAD_U16(x) __builtin_bswap16(*(volatile uint16_t*)(base + PPC_EA(x)))
#define PPC_LOAD_U32(x) __builtin_bswap32(*(volatile uint32_t*)(base + PPC_EA(x)))
#define PPC_LOAD_U64(x) __builtin_bswap64(*(volatile uint64_t*)(base + PPC_EA(x)))
#define PPC_SP_LOAD_U8(x) *(volatile uint8_t*)(base + uint32_t(x))
#define PPC_SP_LOAD_U16(x) __builtin_bswap16(*(volatile uint16_t*)(base + uint32_t(x)))
#define PPC_SP_LOAD_U32(x) __builtin_bswap32(*(volatile uint32_t*)(base + uint32_t(x)))
#define PPC_SP_LOAD_U64(x) __builtin_bswap64(*(volatile uint64_t*)(base + uint32_t(x)))
#endif
#else
#define PPC_EA(x) (x)
#define PPC_GB base
#define PPC_SP_LOAD_U8(x) PPC_LOAD_U8(x)
#define PPC_SP_LOAD_U16(x) PPC_LOAD_U16(x)
#define PPC_SP_LOAD_U32(x) PPC_LOAD_U32(x)
#define PPC_SP_LOAD_U64(x) PPC_LOAD_U64(x)
#endif
#if defined(MW2_PLAIN_MEMORY)
#define PPC_LOAD_U8(x) MW2_PLAIN(8, PPC_EA(x))
#define PPC_LOAD_U16(x) __builtin_bswap16(MW2_PLAIN(16, PPC_EA(x)))
#define PPC_LOAD_U32(x) __builtin_bswap32(MW2_PLAIN(32, PPC_EA(x)))
#define PPC_LOAD_U64(x) __builtin_bswap64(MW2_PLAIN(64, PPC_EA(x)))
#endif

// A hardware register's store is volatile in every form.
#if defined(MW2_PLAIN_MEMORY)
#define MW2_REGISTER_STORE(bits, swap, x, y)                                \
    do { const uint32_t mw2_rea = PPC_EA(x);                                \
         MW2_KEPT(bits, mw2_rea) = swap(y);                                 \
         MW2_MARK_EA(mw2_rea); } while (0)
#define PPC_MM_STORE_U8(x, y)  MW2_REGISTER_STORE(8, MW2_SAME, x, y)
#define PPC_MM_STORE_U16(x, y) MW2_REGISTER_STORE(16, __builtin_bswap16, x, y)
#define PPC_MM_STORE_U64(x, y) MW2_REGISTER_STORE(64, __builtin_bswap64, x, y)
#define MW2_REGISTER_STORE_U32(x, y) MW2_REGISTER_STORE(32, __builtin_bswap32, x, y)
#else
#define MW2_REGISTER_STORE_U32(x, y) PPC_STORE_U32(x, y)
#endif
#define PPC_MM_STORE_U32(x, y)                                              \
    do {                                                                    \
        const uint32_t mw2_ea = (x);                                        \
        const uint32_t mw2_value = (y);                                     \
        MW2_REGISTER_STORE_U32(mw2_ea, mw2_value);                          \
        if ((mw2_ea & 0xFFFF0000u) == 0x7FEA0000u)                          \
            mw2_xma_register_store(mw2_ea, mw2_value);                      \
    } while (0)

// The other guest stores, as switch/recomp.sh rewrites them: stvx and its
// kind (PPC_STORE_V128), stwcx./stdcx. (PPC_CAS_U32/U64) and dcbz (PPC_ZERO).
//
// Horizon cannot make guest memory read-only, so the write watch there
// (gpu/memory_watch.h) is kept by the stores themselves: each one, after its
// data, clears the byte of mw2_dirty for its 4 KB page, and the watch arms a
// page by setting that byte. Two instructions a store. A store that spans
// two pages marks the first: the title's own are aligned, and none of the
// pages a reader watches is written by an unaligned store across its end.
// On the Switch 2 the page marked is the folded one, which the watch reads
// as the bank's either way.
//
// The watch reads the bytes of the physical bank's pages and no others
// (memory_watch.cpp, WrittenInTable: 0xA0000000 to 0xE0000000, both windows),
// and a guest stack is never there: every stack is the runtime's, made by
// kernel::AllocateGuest from the heap below the bank (threads.cpp, main.cpp,
// dpc.cpp, xam_misc.cpp, audio.cpp, gpu.cpp), the executables import nothing
// that makes or switches one, and their code moves r1 only by an offset from
// itself, from the frame pointer taken from it, or back to a value it had
// (the frame's chain, a jump buffer, an unwound context). So the mark of a
// stack store -- PPC_SP_STORE_*: an offset from r1, and the frame's chain
// that stwu writes, which mark_stores.sh names so -- clears a byte nobody
// reads. With MW2_STACK_UNMARKED it is not written: two instructions fewer
// in two stores of five (docs/guest-memory.md has the counts).
#if defined(__SWITCH__) && defined(MW2_STACK_UNMARKED)
#define MW2_FORM_STACK 2
#else
#define MW2_FORM_STACK 0
#endif
#define MW2_SAME(v) (v)
#if defined(__SWITCH__)
extern "C" __attribute__((visibility("hidden"))) uint8_t mw2_dirty[];
#define MW2_MARK_EA(ea) (((volatile uint8_t*)mw2_dirty)[uint32_t(ea) >> 12] = 0)
#define MW2_MARK_AT(p) MW2_MARK_EA((const uint8_t*)(p) - base)
#if defined(MW2_STACK_UNMARKED)
#define MW2_STACK_MARK_EA(ea) ((void)0)
#else
#define MW2_STACK_MARK_EA(ea) MW2_MARK_EA(ea)
#endif
// Where a stack store's data goes: plain where MW2_PLAIN_MEMORY has it and no
// mark follows, volatile like every marked store's otherwise.
#if defined(MW2_PLAIN_MEMORY) && defined(MW2_STACK_UNMARKED)
#define MW2_STACK_PLACE MW2_PLAIN
#else
#define MW2_STACK_PLACE MW2_KEPT
#endif
#define MW2_STACK_EA(x) uint32_t(x)
#define MW2_STORE(place, bits, swap, ea, mark, x, y)                        \
    do { const uint32_t mw2_sea = ea(x);                                    \
         place(bits, mw2_sea) = swap(y);                                    \
         mark(mw2_sea); } while (0)
#define PPC_STORE_U8(x, y)  MW2_STORE(MW2_KEPT, 8, MW2_SAME, PPC_EA, MW2_MARK_EA, x, y)
#define PPC_STORE_U16(x, y) MW2_STORE(MW2_KEPT, 16, __builtin_bswap16, PPC_EA, MW2_MARK_EA, x, y)
#define PPC_STORE_U32(x, y) MW2_STORE(MW2_KEPT, 32, __builtin_bswap32, PPC_EA, MW2_MARK_EA, x, y)
#define PPC_STORE_U64(x, y) MW2_STORE(MW2_KEPT, 64, __builtin_bswap64, PPC_EA, MW2_MARK_EA, x, y)
#define PPC_SP_STORE_U8(x, y)  MW2_STORE(MW2_STACK_PLACE, 8, MW2_SAME, MW2_STACK_EA, MW2_STACK_MARK_EA, x, y)
#define PPC_SP_STORE_U16(x, y) MW2_STORE(MW2_STACK_PLACE, 16, __builtin_bswap16, MW2_STACK_EA, MW2_STACK_MARK_EA, x, y)
#define PPC_SP_STORE_U32(x, y) MW2_STORE(MW2_STACK_PLACE, 32, __builtin_bswap32, MW2_STACK_EA, MW2_STACK_MARK_EA, x, y)
#define PPC_SP_STORE_U64(x, y) MW2_STORE(MW2_STACK_PLACE, 64, __builtin_bswap64, MW2_STACK_EA, MW2_STACK_MARK_EA, x, y)
#define PPC_STORE_V128(p, v)                                                \
    do { simde__m128i* mw2_sp = (p);                                        \
         simde_mm_store_si128(mw2_sp, v);                                   \
         MW2_MARK_AT(mw2_sp); } while (0)
#define PPC_CAS_U32(p, expected, wanted)                                    \
    ({ uint32_t* mw2_cp = (p);                                              \
       const bool mw2_ok = __sync_bool_compare_and_swap(mw2_cp, expected, wanted); \
       MW2_MARK_AT(mw2_cp); mw2_ok; })
#define PPC_CAS_U64(p, expected, wanted)                                    \
    ({ uint64_t* mw2_cp = (p);                                              \
       const bool mw2_ok = __sync_bool_compare_and_swap(mw2_cp, expected, wanted); \
       MW2_MARK_AT(mw2_cp); mw2_ok; })
#define PPC_ZERO(p, value, bytes)                                           \
    do { uint8_t* mw2_zp = (p);                                             \
         memset(mw2_zp, value, bytes);                                      \
         MW2_MARK_AT(mw2_zp); } while (0)
#else
#define MW2_MARK_EA(ea) ((void)0)
#define PPC_STORE_V128(p, v) simde_mm_store_si128(p, v)
#define PPC_CAS_U32(p, expected, wanted) __sync_bool_compare_and_swap(p, expected, wanted)
#define PPC_CAS_U64(p, expected, wanted) __sync_bool_compare_and_swap(p, expected, wanted)
#define PPC_ZERO(p, value, bytes) memset(p, value, bytes)
#if defined(MW2_PLAIN_MEMORY)
#define PPC_STORE_U8(x, y)  (MW2_PLAIN(8, PPC_EA(x)) = (y))
#define PPC_STORE_U16(x, y) (MW2_PLAIN(16, PPC_EA(x)) = __builtin_bswap16(y))
#define PPC_STORE_U32(x, y) (MW2_PLAIN(32, PPC_EA(x)) = __builtin_bswap32(y))
#define PPC_STORE_U64(x, y) (MW2_PLAIN(64, PPC_EA(x)) = __builtin_bswap64(y))
#endif
#define PPC_SP_STORE_U8(x, y)  PPC_STORE_U8(x, y)
#define PPC_SP_STORE_U16(x, y) PPC_STORE_U16(x, y)
#define PPC_SP_STORE_U32(x, y) PPC_STORE_U32(x, y)
#define PPC_SP_STORE_U64(x, y) PPC_STORE_U64(x, y)
#endif

// What the library says of the form it was built in: mark_stores.sh writes
// it into the tree as the value of mw2_ppc_stores_marked, and the watch
// names it in the log's line (memory_watch.cpp, Start). Bit 0: the stores
// keep the watch. Bit 1: MW2_STACK_UNMARKED. Bit 2: MW2_PLAIN_MEMORY.
#define MW2_PPC_MEMORY_FORM (1 | MW2_FORM_STACK | MW2_FORM_PLAIN)

// A build that asked for a form (switch/ppc/CMakeLists.txt: AW_NX_STACK_UNMARKED
// and AW_NX_PLAIN_MEMORY, which give MW2_PPC_FORM_ASKED) and is not given it
// does not compile: a library must not be the usual one and be taken for
// another.
#if defined(MW2_PPC_FORM_ASKED) && (MW2_PPC_FORM_ASKED) != (MW2_PPC_MEMORY_FORM)
#error "the recompiled code's build asked for one memory form and runtime/mmio_hook.h gives another"
#endif
