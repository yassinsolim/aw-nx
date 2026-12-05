#pragma once
// A stand-in for the recompiler's ppc_context.h, for the checks of how the
// recompiled code reaches guest memory (tests/guest_form_test.cpp): the
// registers, the context and the macros that code is written in, with the
// loads and stores volatile unless runtime/mmio_hook.h defined them first --
// as XenonRecomp/XenonUtils/ppc_context.h has them, which needs simde and
// clang and is in no checkout a CI runner has. The vector type is sixteen
// bytes and the three calls the checks' code makes on it. Nothing here is from
// a game.
#include "ppc_config.h"

#ifndef PPC_CONTEXT_H_INCLUDED
#define PPC_CONTEXT_H_INCLUDED

#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef PPC_CONTEXT_ATTRIBUTE
#define PPC_CONTEXT_ATTRIBUTE
#endif
#define PPC_FUNC(x) void x(PPCContext& __restrict PPC_CONTEXT_ATTRIBUTE ctx, uint8_t* base)
#define PPC_FUNC_IMPL(x) extern "C" PPC_FUNC(x)
#define PPC_EXTERN_FUNC(x) extern PPC_FUNC(x)
#define PPC_WEAK_FUNC(x) __attribute__((weak,noinline)) PPC_FUNC(x)

#define PPC_FUNC_PROLOGUE() ((void)0)

#ifndef PPC_LOAD_U8
#define PPC_LOAD_U8(x) *(volatile uint8_t*)(base + (x))
#endif

#ifndef PPC_LOAD_U16
#define PPC_LOAD_U16(x) __builtin_bswap16(*(volatile uint16_t*)(base + (x)))
#endif

#ifndef PPC_LOAD_U32
#define PPC_LOAD_U32(x) __builtin_bswap32(*(volatile uint32_t*)(base + (x)))
#endif

#ifndef PPC_LOAD_U64
#define PPC_LOAD_U64(x) __builtin_bswap64(*(volatile uint64_t*)(base + (x)))
#endif

#ifndef PPC_STORE_U8
#define PPC_STORE_U8(x, y) *(volatile uint8_t*)(base + (x)) = (y)
#endif

#ifndef PPC_STORE_U16
#define PPC_STORE_U16(x, y) *(volatile uint16_t*)(base + (x)) = __builtin_bswap16(y)
#endif

#ifndef PPC_STORE_U32
#define PPC_STORE_U32(x, y) *(volatile uint32_t*)(base + (x)) = __builtin_bswap32(y)
#endif

#ifndef PPC_STORE_U64
#define PPC_STORE_U64(x, y) *(volatile uint64_t*)(base + (x)) = __builtin_bswap64(y)
#endif

#ifndef PPC_MM_STORE_U8
#define PPC_MM_STORE_U8(x, y)   PPC_STORE_U8 (x, y)
#endif

#ifndef PPC_MM_STORE_U16
#define PPC_MM_STORE_U16(x, y)  PPC_STORE_U16(x, y)
#endif

#ifndef PPC_MM_STORE_U32
#define PPC_MM_STORE_U32(x, y)  PPC_STORE_U32(x, y)
#endif

#ifndef PPC_MM_STORE_U64
#define PPC_MM_STORE_U64(x, y)  PPC_STORE_U64(x, y)
#endif

#define PPC_LOOKUP_FUNC(x, y) *(PPCFunc**)(x + PPC_IMAGE_BASE + PPC_IMAGE_SIZE + (uint64_t(uint32_t(y) - PPC_CODE_BASE) * 2))

#ifndef PPC_CALL_INDIRECT_FUNC
#define PPC_CALL_INDIRECT_FUNC(x) (PPC_LOOKUP_FUNC(base, x))(ctx, base)
#endif

typedef void PPCFunc(struct PPCContext& __restrict__ PPC_CONTEXT_ATTRIBUTE ctx, uint8_t* base);

union PPCRegister
{
    int8_t s8;
    uint8_t u8;
    int16_t s16;
    uint16_t u16;
    int32_t s32;
    uint32_t u32;
    int64_t s64;
    uint64_t u64;
    float f32;
    double f64;
};

struct PPCXERRegister
{
    uint8_t so;
    uint8_t ov;
    uint8_t ca;
};

struct PPCCRRegister
{
    uint8_t lt;
    uint8_t gt;
    uint8_t eq;
    uint8_t so;

    template<typename T>
    inline void compare(T left, T right, const PPCXERRegister& xer) noexcept
    {
        lt = left < right;
        gt = left > right;
        eq = left == right;
        so = xer.so;
    }
};

union alignas(0x10) PPCVRegister
{
    uint8_t u8[16];
    uint32_t u32[4];
};

// The guest's memory-ordering instructions, as the repository's patch to the
// recompiler has them.
#if defined(__aarch64__) || defined(_M_ARM64)
#define PPC_LWSYNC() __asm__ __volatile__("dmb ish" ::: "memory")
#define PPC_SYNC() __asm__ __volatile__("dmb ish" ::: "memory")
#define PPC_EIEIO() __asm__ __volatile__("dmb ishst" ::: "memory")
#else
#define PPC_LWSYNC() ((void)0)
#define PPC_SYNC() ((void)0)
#define PPC_EIEIO() ((void)0)
#endif

struct PPCFPSCRRegister
{
    inline void disableFlushMode() noexcept {}
};

struct PPCContext
{
    PPCRegister r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, r13, r14, r15, r16,
        r17, r18, r19, r20, r21, r22, r23, r24, r25, r26, r27, r28, r29, r30, r31;
    PPCRegister f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13;
    uint64_t lr;
    PPCRegister ctr;
    PPCXERRegister xer;
    PPCRegister reserved;
    uint32_t msr;
    PPCFPSCRRegister fpscr;
    PPCCRRegister cr0, cr1, cr2, cr3, cr4, cr5, cr6, cr7;
    PPCVRegister v0, v1, v2, v3;
};

// simde's vector of sixteen bytes, and what the checks' code does with one:
// loads it, stores it, and reverses its bytes through a table.
struct simde__m128i
{
    uint8_t bytes[16];
};

inline simde__m128i simde_mm_load_si128(const simde__m128i* from)
{
    simde__m128i value;
    std::memcpy(&value, from, sizeof(value));
    return value;
}

inline void simde_mm_store_si128(simde__m128i* to, simde__m128i value)
{
    std::memcpy(to, &value, sizeof(value));
}

inline simde__m128i simde_mm_shuffle_epi8(simde__m128i value, simde__m128i order)
{
    simde__m128i shuffled;
    for (size_t i = 0; i < 16; i++)
        shuffled.bytes[i] = (order.bytes[i] & 0x80) ? 0 : value.bytes[order.bytes[i] & 0xF];
    return shuffled;
}

inline uint8_t VectorMaskL[] = { 0x0F, 0x0E, 0x0D, 0x0C, 0x0B, 0x0A, 0x09, 0x08,
                                 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00 };

#endif
