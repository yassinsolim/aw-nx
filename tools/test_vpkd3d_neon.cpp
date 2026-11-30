// aw-nx (2026-11-30): tools/vpkd3d_neon.py's NEON form of vpkd3d128 type 2 against the generator's lane lines.
// An AArch64 build (run on the PC under qemu-user):
//   python3 tools/vpkd3d_neon.py --macros /tmp/vpkd3d_macros.inc
//   aarch64-linux-gnu-g++ -std=c++20 -O2 -static -I/tmp tools/test_vpkd3d_neon.cpp -o /tmp/test_vpkd3d && qemu-aarch64-static /tmp/test_vpkd3d
// Both forms are in this file: the macro as the build has it, and the lane lines written out as the generator does.
// Compared: the packed word and the scratch register the lines leave, for the bounds and their neighbours, zeros,
// infinities, quiet and signalling NaNs with payloads in the low bits, denormals, and random bit patterns, in the
// default float mode and in the flush mode the generated code runs in (FPCR.FZ).
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

constexpr float kPack2101010_Min10 = std::bit_cast<float>(0x403FFE01u);
constexpr float kPack2101010_Max10 = std::bit_cast<float>(0x404001FFu);
constexpr float kPack2101010_Min2 = std::bit_cast<float>(0x40400000u);
constexpr float kPack2101010_Max2 = std::bit_cast<float>(0x40400003u);

#include "vpkd3d_macros.inc"

union Reg {
  float f32;
  uint32_t u32;
};
union alignas(16) VReg {
  float f32[4];
  uint32_t u32[4];
};

#if !defined(__aarch64__)
#error "an AArch64 build: the NEON form is what is tested"
#endif

__attribute__((noinline)) static void Lanes(VReg& vTemp, Reg& temp, const VReg& s) {
  vTemp.u32[0] = 0;
  temp.f32 = s.f32[3] < kPack2101010_Min10 ? kPack2101010_Min10 : (s.f32[3] > kPack2101010_Max10 ? kPack2101010_Max10 : s.f32[3]);
  vTemp.u32[0] = temp.u32 & 0x3FF;
  temp.f32 = s.f32[2] < kPack2101010_Min10 ? kPack2101010_Min10 : (s.f32[2] > kPack2101010_Max10 ? kPack2101010_Max10 : s.f32[2]);
  vTemp.u32[0] |= (temp.u32 & 0x3FF) << 10;
  temp.f32 = s.f32[1] < kPack2101010_Min10 ? kPack2101010_Min10 : (s.f32[1] > kPack2101010_Max10 ? kPack2101010_Max10 : s.f32[1]);
  vTemp.u32[0] |= (temp.u32 & 0x3FF) << 20;
  temp.f32 = s.f32[0] < kPack2101010_Min2 ? kPack2101010_Min2 : (s.f32[0] > kPack2101010_Max2 ? kPack2101010_Max2 : s.f32[0]);
  vTemp.u32[0] |= (temp.u32 & 0x3) << 30;
}

__attribute__((noinline)) static void Neon(VReg& vTemp, Reg& temp, const VReg& s) {
  REX_VPKD3D_2101010(vTemp, temp, s);
}

static const uint32_t kEdges[] = {
    0x403FFE00u, 0x403FFE01u, 0x403FFE02u, 0x404001FEu, 0x404001FFu, 0x40400200u, 0x40400000u, 0x40400001u,
    0x40400002u, 0x40400003u, 0x40400004u, 0x403FFFFFu, 0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u,
    0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7FC003FFu, 0x7F8003FFu, 0xFF800155u, 0x7FA00201u,
    0x00000001u, 0x007FFFFFu, 0x80000155u, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0xC0400000u, 0x40490FDBu};

int main() {
  unsigned long long compared = 0, different = 0;
  for (int flush = 0; flush < 2; ++flush) {
    uint64_t fpcr;
    __asm__("mrs %0, fpcr" : "=r"(fpcr));
    fpcr = flush ? (fpcr | (1ull << 24)) : (fpcr & ~(1ull << 24));
    __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
    std::mt19937 rng(20261130u + flush);
    const size_t edges = sizeof(kEdges) / sizeof(kEdges[0]);
    const auto check = [&](const VReg& s) {
      VReg a{}, b{};
      Reg ta{}, tb{};
      a.u32[1] = b.u32[1] = 0x11111111u;  // only lane 0 of the scratch vector is written
      Lanes(a, ta, s);
      Neon(b, tb, s);
      ++compared;
      if (std::memcmp(&a, &b, sizeof(a)) != 0 || ta.u32 != tb.u32) {
        if (++different <= 8)
          std::printf("DIFFERENT (flush %d): %08x %08x %08x %08x -> lanes %08x temp %08x, NEON %08x temp %08x\n", flush,
                      s.u32[0], s.u32[1], s.u32[2], s.u32[3], a.u32[0], ta.u32, b.u32[0], tb.u32);
      }
    };
    for (size_t i = 0; i < edges; ++i)  // every edge in every lane, the others from three more edges
      for (size_t j = 0; j < edges; ++j)
        for (int lane = 0; lane < 4; ++lane) {
          VReg s;
          for (int k = 0; k < 4; ++k) s.u32[k] = kEdges[(j + 7 * k) % edges];
          s.u32[lane] = kEdges[i];
          check(s);
        }
    for (int n = 0; n < 4000000; ++n) {
      VReg s;
      for (int k = 0; k < 4; ++k) {
        const uint32_t r = rng();
        // a third near the bounds (3.0 with small mantissa offsets either way), a third edges, a third any bits
        s.u32[k] = r % 3 == 0 ? 0x40400000u + int32_t(rng() % 4096) - 2048 : r % 3 == 1 ? kEdges[rng() % edges] : rng();
      }
      check(s);
    }
  }
  std::printf("vpkd3d128 type 2: %llu vectors compared, %llu different\n", compared, different);
  return different ? 1 : 0;
}
