// aw-nx (2026-11-30): rex::ppc::LoadVectorUnaligned (tools/vec_lvlrx_load.py's fused form of lvlx + lvrx + vor)
// against the instructions' own definition, byte by byte. Any host (the Switch's form: AArch64 under qemu-user):
//   aarch64-linux-gnu-g++ -std=c++20 -O2 -static -Isdk/include -Isdk/thirdparty/simde tools/test_vec_lvlrx.cpp \
//       -o /tmp/test_vec_lvlrx && qemu-aarch64-static /tmp/test_vec_lvlrx
// The definition (PowerPC, big-endian; a register's guest byte j is u8[15 - j] in the generated code):
//   lvlx EA: guest bytes 0 .. 15 - (EA & 15) = MEM[EA ..], zeros after;
//   lvrx EB: guest bytes 16 - (EB & 15) .. 15 = MEM[EB - (EB & 15) .. EB - 1], zeros before (all zero when aligned).
// The app's forms self-check ("LvlrxOr") compares with the generator's table lookups on the device.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

#include <simde/x86/avx2.h>  // vec_batch1.h uses simde_mm_sllv_epi32 without including it

#include <rex/ppc/vec_batch1.h>

int main() {
  std::mt19937 rng(20261130u);
  alignas(16) static uint8_t mem[64];
  unsigned long long compared = 0, different = 0;
  for (int n = 0; n < 200000; ++n) {
    for (auto& b : mem) b = uint8_t(rng());
    for (uint32_t ea = 16; ea < 32; ++ea) {
      uint8_t guest[16] = {};
      for (uint32_t j = 0; j < 16 - (ea & 15); ++j) guest[j] |= mem[ea + j];  // lvlx EA
      const uint32_t eb = ea + 16;                                             // lvrx EA + 16
      for (uint32_t m = 0; m < (eb & 15); ++m) guest[16 - (eb & 15) + m] |= mem[eb - (eb & 15) + m];
      alignas(16) uint8_t want[16], got[16];
      for (int j = 0; j < 16; ++j) want[15 - j] = guest[j];
      simde_mm_store_si128(reinterpret_cast<simde__m128i*>(got), rex::ppc::LoadVectorUnaligned(mem + ea));
      ++compared;
      if (std::memcmp(want, got, 16) != 0 && ++different <= 4) std::printf("DIFFERENT at offset %u\n", ea & 15);
    }
  }
  std::printf("lvlx + lvrx + vor: %llu loads compared, %llu different\n", compared, different);
  return different ? 1 : 0;
}
