// Operations on a whole guest vector, written so that the compiler sees what they are (the Switch build's
// generated code; tools/direct_calls.py --vectors writes them into the copies that build compiles, AW_NX_VECTORS in
// switch/ppc/CMakeLists.txt). The results are the same to the bit.
//
// The byte order. The recompiler keeps a vector register with its bytes in the opposite order from guest memory's, so
// lvx and stvx are a load or a store and a table lookup, simde_mm_shuffle_epi8(value, *(simde__m128i*)VectorMaskL).
// The table is a variable, as far as a compiler knows: it is loaded again after any store that might have written it,
// the lookup is an operation nothing is known of, and a vector copied from one place to another is turned round twice.
//
// The packed normal (vupkd3d128, vpkd3d128: three components of ten bits and one of two in a word, each in a register
// as the float 3.0 with the number added to its bits). The recompiler takes it apart and puts it together a component
// at a time in ordinary registers, about 45 instructions for the two; the skinning does that four times a vertex.
//
// Included after ppc_recomp_shared.h, whose SIMDe names these are.
#pragma once

typedef uint8_t PPCBytes16 __attribute__((vector_size(16)));
typedef uint32_t PPCWords4 __attribute__((vector_size(16)));
typedef int32_t PPCInts4 __attribute__((vector_size(16)));

static inline __attribute__((always_inline)) simde__m128i PPC_REVERSED(simde__m128i value)
{
    const PPCBytes16 bytes = (PPCBytes16)value;
    return (simde__m128i)__builtin_shufflevector(bytes, bytes, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
}

// x, y and z begin at bits 0, 10 and 20 of the word and w is bits 30 and 31, which vupkd3d128 does not sign-extend;
// w is the register's first word here and x its last.
static inline __attribute__((always_inline)) simde__m128i PPC_NORMAL_UNPACKED(uint32_t packed)
{
    const PPCWords4 word = {packed, packed, packed, packed};
    const PPCInts4 top = (PPCInts4)((word >> (PPCWords4){8, 0, 0, 0}) << (PPCWords4){0, 2, 12, 22});
    return (simde__m128i)((PPCWords4)(top >> 22) + 0x40400000u);
}

static inline __attribute__((always_inline)) uint32_t PPC_NORMAL_PACKED(simde__m128i value)
{
    PPCInts4 number = (PPCInts4)((PPCWords4)value - 0x40400000u);
    number = __builtin_elementwise_max(number, (PPCInts4){-2, -512, -512, -512});
    number = __builtin_elementwise_min(number, (PPCInts4){1, 511, 511, 511});
    const PPCWords4 placed = ((PPCWords4)number & (PPCWords4){0x3, 0x3FF, 0x3FF, 0x3FF}) << (PPCWords4){30, 0, 10, 20};
    return __builtin_reduce_add(placed); // no two have a bit in common
}
