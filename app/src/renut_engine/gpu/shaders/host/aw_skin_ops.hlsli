// aw-nx (2026-12-01, aw_gpu_skin): the operations aw_skin_kernels.hlsli is written in, each value as its 32 bits.
// Text both HLSL (aw_skin_cs.hlsl) and C++ (tools/test_aw_skin.cpp, which gives uint, asfloat, asuint, AW_MAD and rsqrt
// as the CPU's kernels compute them) read. AW_PRECISE: HLSL's precise, nothing in C++. AW_MAD(a, b, c): a * b + c as
// the build's CPU kernels round it (fused on the Switch, the product rounded first on a PC).
uint AwMul(uint a, uint b) { AW_PRECISE float r = asfloat(a) * asfloat(b); return asuint(r); }
uint AwAdd(uint a, uint b) { AW_PRECISE float r = asfloat(a) + asfloat(b); return asuint(r); }
uint AwSub(uint a, uint b) { AW_PRECISE float r = asfloat(a) - asfloat(b); return asuint(r); }
uint AwMadd(uint a, uint b, uint c) { AW_PRECISE float r = AW_MAD(asfloat(a), asfloat(b), asfloat(c)); return asuint(r); }
// -(a * b - c): -0 where a * b == c, as the 360's vnmsubfp.
uint AwNmsub(uint a, uint b, uint c) { AW_PRECISE float r = -AW_MAD(asfloat(a), asfloat(b), -asfloat(c)); return asuint(r); }
uint AwAnd(uint a, uint b) { return a & b; }
uint AwOr(uint a, uint b) { return a | b; }
uint AwAndnot(uint a, uint b) { return ~a & b; }
uint AwRsqrte(uint a) { AW_PRECISE float r = rsqrt(asfloat(a)); return asuint(r); }
uint AwI2f(uint a) { return asuint(float(int(a))); }
uint AwCfux16(uint a) { return asuint(float(a) * (1.0f / 65536.0f)); }
// vupkd3d128's fields of a 2:10:10:10 word: 3.0 plus the field in the float's low bits (the low field a NaN at -512).
uint AwUpk3(uint w)
{
    const int t = int(w << 22) >> 22;
    return t == -512 ? 0x7FC00000u : uint(t + 0x40400000);
}
uint AwUpk2(uint w) { return uint((int(w << 12) >> 22) + 0x40400000); }
uint AwUpk1(uint w) { return uint((int(w << 2) >> 22) + 0x40400000); }
uint AwUpk0(uint w) { return (w >> 30) | 0x3F800000u; }
// vpkd3d128 to 2:10:10:10: each lane clamped to its field's range around 3.0, then the float's own low bits.
uint AwClamped(uint x, uint lo, uint hi)
{
    const float f = asfloat(x);
    if (f < asfloat(lo))
        return lo;
    if (f > asfloat(hi))
        return hi;
    return x;
}
uint AwPack(uint l0, uint l1, uint l2, uint l3)
{
    return ((AwClamped(l0, 0x40400000u, 0x40400003u) & 3u) << 30) |
           ((AwClamped(l1, 0x403FFE01u, 0x404001FFu) & 0x3FFu) << 20) |
           ((AwClamped(l2, 0x403FFE01u, 0x404001FFu) & 0x3FFu) << 10) |
           (AwClamped(l3, 0x403FFE01u, 0x404001FFu) & 0x3FFu);
}
