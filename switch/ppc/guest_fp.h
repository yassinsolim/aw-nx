// The PowerPC's negated multiply-adds as the console computes them (the Switch build's generated code).
//
// vnmsubfp, fnmsub(s) and fnmadd(s) negate their result, but not when it is a NaN: "a QNaN result is not negated"
// (AltiVec Technology Programming Environments Manual, rev. 3, vnmsubfp). The recompiler writes them as the
// multiply-add with its sign flipped whatever it is,
//     simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(a, c), b), <the four sign bits>)        -(a * c - b)
// which leaves a NaN of the other sign. The compiler then folds that flip into the operations around it (an add
// of a negated value is a subtraction: the same number for every number, and another NaN), and not in the same
// places from one build to the next: on 5 December 2026 two of awmp17's functions (sub_8229CE78, sub_8229D3F8)
// given a NaN left other bytes in a ThinLTO library than in a plain one, and neither left the console's.
// tools/direct_calls.py --fp-exact writes these two helpers in the flip's place, in the copies the Switch build
// compiles (-DAW_NX_FP_EXACT, switch/ppc/CMakeLists.txt); tests/direct_calls_test.py runs them.
//
// A NaN is told by its bits (the exponent all ones and a fraction that is not zero), not by a comparison, so
// that no floating-point operation is added that the mode of the moment could touch or the compiler rewrite.
// Included after ppc_recomp_shared.h, whose SIMDe names these are.
#pragma once

static inline __attribute__((always_inline)) simde__m128 PPC_NEGATE_UNLESS_NAN_PS(simde__m128 value)
{
    const simde__m128i bits = simde_mm_castps_si128(value);
    const simde__m128i nan = simde_mm_cmpgt_epi32(simde_mm_and_si128(bits, simde_mm_set1_epi32(0x7FFFFFFF)),
                                                 simde_mm_set1_epi32(0x7F800000));
    return simde_mm_castsi128_ps(
        simde_mm_xor_si128(bits, simde_mm_andnot_si128(nan, simde_mm_set1_epi32(int(0x80000000)))));
}

static inline __attribute__((always_inline)) double PPC_NEGATE_UNLESS_NAN(double value)
{
    uint64_t bits;
    __builtin_memcpy(&bits, &value, sizeof bits);
    if ((bits & 0x7FFFFFFFFFFFFFFFull) <= 0x7FF0000000000000ull) bits ^= 0x8000000000000000ull;
    __builtin_memcpy(&value, &bits, sizeof bits);
    return value;
}

// Of a single, as tools/single_floats.py writes them.
static inline __attribute__((always_inline)) float PPC_NEGATE_UNLESS_NAN(float value)
{
    uint32_t bits;
    __builtin_memcpy(&bits, &value, sizeof bits);
    if ((bits & 0x7FFFFFFFu) <= 0x7F800000u) bits ^= 0x80000000u;
    __builtin_memcpy(&value, &bits, sizeof bits);
    return value;
}
