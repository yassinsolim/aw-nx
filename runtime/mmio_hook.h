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
#define PPC_LOAD_U8(x) *(volatile uint8_t*)(base + PPC_EA(x))
#define PPC_LOAD_U16(x) __builtin_bswap16(*(volatile uint16_t*)(base + PPC_EA(x)))
#define PPC_LOAD_U32(x) __builtin_bswap32(*(volatile uint32_t*)(base + PPC_EA(x)))
#define PPC_LOAD_U64(x) __builtin_bswap64(*(volatile uint64_t*)(base + PPC_EA(x)))
#define PPC_SP_LOAD_U8(x) *(volatile uint8_t*)(base + uint32_t(x))
#define PPC_SP_LOAD_U16(x) __builtin_bswap16(*(volatile uint16_t*)(base + uint32_t(x)))
#define PPC_SP_LOAD_U32(x) __builtin_bswap32(*(volatile uint32_t*)(base + uint32_t(x)))
#define PPC_SP_LOAD_U64(x) __builtin_bswap64(*(volatile uint64_t*)(base + uint32_t(x)))
#else
#define PPC_EA(x) (x)
#define PPC_GB base
#define PPC_SP_LOAD_U8(x) PPC_LOAD_U8(x)
#define PPC_SP_LOAD_U16(x) PPC_LOAD_U16(x)
#define PPC_SP_LOAD_U32(x) PPC_LOAD_U32(x)
#define PPC_SP_LOAD_U64(x) PPC_LOAD_U64(x)
#endif

#define PPC_MM_STORE_U32(x, y)                                              \
    do {                                                                    \
        const uint32_t mw2_ea = (x);                                        \
        const uint32_t mw2_value = (y);                                     \
        PPC_STORE_U32(mw2_ea, mw2_value);                                   \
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
// AW_NX_SP_UNMARKED (CMake's option of the same name, OFF): the stores at an
// offset from r1 are made without the mark, on either console. The watch reads
// only the bytes of the bank's pages (0xA0000000 up), and every guest stack is
// below them (kernel/guest_stack.h warns of one that is not), so those marks
// are never read. Every other store keeps its mark, stwu's included.
#if defined(__SWITCH__)
extern "C" __attribute__((visibility("hidden"))) uint8_t mw2_dirty[];
#define MW2_MARK_EA(ea) (((volatile uint8_t*)mw2_dirty)[uint32_t(ea) >> 12] = 0)
#define MW2_MARK_AT(p) MW2_MARK_EA((const uint8_t*)(p) - base)
#define MW2_SAME(v) (v)
#define MW2_STACK_EA(x) uint32_t(x)
#define MW2_STORE(type, swap, ea, x, y)                                     \
    do { const uint32_t mw2_sea = ea(x);                                    \
         *(volatile type*)(base + mw2_sea) = swap(y);                       \
         MW2_MARK_EA(mw2_sea); } while (0)
#define PPC_STORE_U8(x, y)  MW2_STORE(uint8_t, MW2_SAME, PPC_EA, x, y)
#define PPC_STORE_U16(x, y) MW2_STORE(uint16_t, __builtin_bswap16, PPC_EA, x, y)
#define PPC_STORE_U32(x, y) MW2_STORE(uint32_t, __builtin_bswap32, PPC_EA, x, y)
#define PPC_STORE_U64(x, y) MW2_STORE(uint64_t, __builtin_bswap64, PPC_EA, x, y)
#if defined(AW_NX_SP_UNMARKED)
#define MW2_STORE_UNMARKED(type, swap, x, y) ((void)(*(volatile type*)(base + MW2_STACK_EA(x)) = swap(y)))
#define PPC_SP_STORE_U8(x, y)  MW2_STORE_UNMARKED(uint8_t, MW2_SAME, x, y)
#define PPC_SP_STORE_U16(x, y) MW2_STORE_UNMARKED(uint16_t, __builtin_bswap16, x, y)
#define PPC_SP_STORE_U32(x, y) MW2_STORE_UNMARKED(uint32_t, __builtin_bswap32, x, y)
#define PPC_SP_STORE_U64(x, y) MW2_STORE_UNMARKED(uint64_t, __builtin_bswap64, x, y)
#elif defined(MW2_APERTURE_FOLD)
#define PPC_SP_STORE_U8(x, y)  MW2_STORE(uint8_t, MW2_SAME, MW2_STACK_EA, x, y)
#define PPC_SP_STORE_U16(x, y) MW2_STORE(uint16_t, __builtin_bswap16, MW2_STACK_EA, x, y)
#define PPC_SP_STORE_U32(x, y) MW2_STORE(uint32_t, __builtin_bswap32, MW2_STACK_EA, x, y)
#define PPC_SP_STORE_U64(x, y) MW2_STORE(uint64_t, __builtin_bswap64, MW2_STACK_EA, x, y)
#endif
#define PPC_STORE_V128(p, v)                                                \
    do { simde__m128i* mw2_sp = (p);                                        \
         simde_mm_store_si128(mw2_sp, v);                                   \
         MW2_MARK_AT(mw2_sp); } while (0)
// A conditional store of the value just loaded, which is how the title's
// compiler ends an InterlockedCompareExchange that did not match, writes
// nothing: it only makes sure the value is still there. The job loops do one
// for each of their job types in every search, all on one word, and as a store
// each takes the line from the other cores. The barrier keeps what the store
// gave: whoever changes the word after this look sees everything written
// before it.
template <class T>
static inline bool mw2_same_still(const T* p, T expected)
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return __atomic_load_n(p, __ATOMIC_ACQUIRE) == expected;
}
#define MW2_CAS(type, p, expected, wanted)                                  \
    ({ type* mw2_cp = (p);                                                  \
       const type mw2_old = type(expected), mw2_new = type(wanted);         \
       bool mw2_ok;                                                         \
       if (mw2_old == mw2_new)                                              \
           mw2_ok = mw2_same_still(mw2_cp, mw2_old);                        \
       else                                                                 \
       {                                                                    \
           mw2_ok = __sync_bool_compare_and_swap(mw2_cp, mw2_old, mw2_new); \
           MW2_MARK_AT(mw2_cp);                                             \
       }                                                                    \
       mw2_ok; })
#define PPC_CAS_U32(p, expected, wanted) MW2_CAS(uint32_t, p, expected, wanted)
#define PPC_CAS_U64(p, expected, wanted) MW2_CAS(uint64_t, p, expected, wanted)
#define PPC_ZERO(p, value, bytes)                                           \
    do { uint8_t* mw2_zp = (p);                                             \
         memset(mw2_zp, value, bytes);                                      \
         MW2_MARK_AT(mw2_zp); } while (0)
#else
#define PPC_STORE_V128(p, v) simde_mm_store_si128(p, v)
#define PPC_CAS_U32(p, expected, wanted) __sync_bool_compare_and_swap(p, expected, wanted)
#define PPC_CAS_U64(p, expected, wanted) __sync_bool_compare_and_swap(p, expected, wanted)
#define PPC_ZERO(p, value, bytes) memset(p, value, bytes)
#endif

// Where nothing above said otherwise, a stack's store is a store like any.
#if !defined(PPC_SP_STORE_U8)
#define PPC_SP_STORE_U8(x, y)  PPC_STORE_U8(x, y)
#define PPC_SP_STORE_U16(x, y) PPC_STORE_U16(x, y)
#define PPC_SP_STORE_U32(x, y) PPC_STORE_U32(x, y)
#define PPC_SP_STORE_U64(x, y) PPC_STORE_U64(x, y)
#endif
