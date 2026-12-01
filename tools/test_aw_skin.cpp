// aw-nx (2026-12-01): the skinning kernels' hand natives (app/src/cpu/hot/aw_skin_natives.h, tools/aw_skin_soa.py)
// against the generated copies of the same functions, on any host. Both run through the copy of sub_825BB460 itself
// (app/generated/hot/n_825BB460.h, the form that runs on the console): once with aw_skin_native off (the copies' own
// statements) and once with it on, from the same guest memory and registers, and every byte of guest memory the call
// can write is compared: the vertices, the stack frame, the store cards.
//
//   tools/test_aw_skin.sh            (WSL: aarch64 under qemu-user with the Switch build's definitions, and x86-64)
//   test_aw_skin <out/renut_image.bin> [calls] [seed]
//
// Inputs: every blend of one to four kernels a call, counts 0 to 67 (odd ones too: the kernels work in pairs) and now
// and then a few hundred; vertex strides 20, 24 and 32; packed words at their bounds (the -512 field that unpacks to a
// NaN); bone tables of plain rotations and matrices, hostile ones (infinities, zeros, denormals, huge and tiny values,
// the default NaN of either sign) and ones with NaN payloads and signalling NaNs; the output aligned and not (a kernel
// whose own output is not aligned is declined; still compared).
//
// What "the same" is for a NaN. Where two NaNs meet in an add, a multiply or a fused multiply-add the result is one
// of the two, by operand order, and the compiler is free to swap the operands of an add or a multiply: the copies'
// own NaNs depend on the build (the guard on the console has taken two stored NaNs that differ in sign as the same
// since 2026-11-30 for that reason). So:
//   - plain and hostile inputs (every NaN the default one, 7FC00000 or FFC00000): a position word may differ in a
//     NaN's sign and nothing else; the two packed words must be equal (a NaN's low bits are zero either way);
//   - payload inputs: a position word may be another NaN; the packed words of a vertex with a NaN in its position
//     (its rotation was NaN) are not compared, nor the two-bit field of any (the fourth lane of a normal can be a
//     NaN by itself). Everything else byte for byte, in every mode.
// The run-time tables (the game's start-up code writes them; zero in the image) are filled as tools/aw_skin_soa.py
// takes them; with other bytes in them the natives decline, which a second pass checks.
#include <sys/mman.h>

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "cpu/banjo_hot_prelude.h"

#ifndef AW_SKIN_NATIVES
#error "the generated code's vector macros are not defined: the natives are not in this build"
#endif

namespace banjo::hand::awskin {
static bool g_on = false;
bool On() { return g_on; }
std::atomic<uint64_t> g_calls{0}, g_vertices{0}, g_declined{0};
}  // namespace banjo::hand::awskin
// aw-nx (2026-12-01, aw_gpu_skin): no call is taken for the GPU here; the GPU's kernels are compared below.
namespace banjo::awgpuskin {
bool On() { return false; }
bool Take(uint32_t, PPCContext&, uint8_t*) { return false; }
}  // namespace banjo::awgpuskin

#include "hot/n_825BB460.h"

// What the pch asks of a build that is not the Switch's: the census (nothing) and the check of a folded read-only
// constant against guest memory (the image's bytes are in both arenas, so a mismatch is a fault of this test).
namespace rex::syscount {
void CensusSite(unsigned) {}
}  // namespace rex::syscount
extern "C" {
volatile unsigned long long g_rex_ro_checked = 0;
void RexRoMismatch(unsigned address) noexcept {
  printf("a read-only constant differs from the image at %08X\n", address);
  exit(3);
}
}

namespace {

constexpr uint64_t kArena = 0x100000000ull;
constexpr uint32_t kSurf = 0x40001000u, kSrc = 0x41000000u, kBlend = 0x42000000u, kMatrices = 0x43000000u,
                   kQuats = 0x44000000u, kOut = 0xBD300000u, kStack = 0x7000F000u;
constexpr uint32_t kSrcBytes = 0x40000u, kBlendBytes = 0x10000u, kBoneBytes = 0x12000u, kOutBytes = 0x40000u;

struct Arena {
  uint8_t* base = nullptr;
  void Map() {
    base = static_cast<uint8_t*>(mmap(nullptr, kArena + 0x10000, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
    if (base == MAP_FAILED) {
      perror("mmap");
      exit(2);
    }
  }
};

void Put32(uint8_t* p, uint32_t v) {
  v = __builtin_bswap32(v);
  memcpy(p, &v, 4);
}
void Put16(uint8_t* p, uint16_t v) {
  v = __builtin_bswap16(v);
  memcpy(p, &v, 2);
}

std::mt19937_64 g_rng;
uint32_t R(uint32_t n) { return uint32_t(g_rng() % n); }

uint32_t HostileFloat(bool payloads) {
  switch (R(16)) {
    case 0: return 0x7FC00000u | (payloads ? R(0x400000) : 0);   // a quiet NaN (with a payload)
    case 1: return 0xFFC00000u | (payloads ? R(0x400000) : 0);
    case 2: return payloads ? 0x7F800001u + R(0x3FFFFF) : 0x7FC00000u;   // a signalling NaN
    case 3: return 0x7F800000u;
    case 4: return 0xFF800000u;
    case 5: return 0x00000000u;
    case 6: return 0x80000000u;
    case 7: return R(0x800000);                                  // a denormal
    case 8: return 0x80000000u | R(0x800000);
    case 9: return 0x7F000000u | R(0x7FFFFF);                    // huge
    case 10: return 0x00800000u + R(0x100000);                   // tiny
    default: {
      const uint32_t w = uint32_t(g_rng());   // any word; a NaN among them keeps its payload only where asked
      return !payloads && (w & 0x7F800000u) == 0x7F800000u && (w & 0x007FFFFFu) ? (w & 0x80000000u) | 0x7FC00000u : w;
    }
  }
}
uint32_t PlainFloat(float scale) {
  const float f = (float(int32_t(g_rng() >> 40)) / float(1 << 23) - 1.0f) * scale;   // [-scale, scale)
  uint32_t u;
  memcpy(&u, &f, 4);
  return u;
}
uint32_t PackedWord() {
  static const uint32_t fields[] = {0x200, 0x201, 0x1FF, 0x000, 0x001, 0x3FF};   // -512, -511, 511, 0, 1, -1
  uint32_t w = uint32_t(g_rng());
  if (R(4) == 0) {
    w = R(4) << 30;
    for (int k = 0; k < 3; ++k) w |= fields[R(6)] << (10 * k);
  }
  return w;
}

// The same bytes into both arenas.
struct Pair {
  Arena a, b;
  void Bytes(uint32_t at, const void* p, size_t n) {
    memcpy(a.base + at, p, n);
    memcpy(b.base + at, p, n);
  }
  void W32(uint32_t at, uint32_t v) {
    Put32(a.base + at, v);
    Put32(b.base + at, v);
  }
  void W16(uint32_t at, uint16_t v) {
    Put16(a.base + at, v);
    Put16(b.base + at, v);
  }
  void Fill(uint32_t at, size_t n, uint8_t v) {
    memset(a.base + at, v, n);
    memset(b.base + at, v, n);
  }
};

void Tables(Pair& m, bool as_taken) {
  static const uint8_t t3730[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 0x1C, 0x1D, 0x1E, 0x1F};
  static const uint8_t shift8[16] = {8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
  static const uint8_t weight[16] = {0x10, 0x10, 0, 1, 0x10, 0x10, 0, 1, 0x10, 0x10, 0, 1, 0x10, 0x10, 0, 1};
  m.Bytes(0x843A3730u, t3730, 16);
  m.Bytes(0x843A3640u, shift8, 16);
  m.Bytes(0x843A3840u, shift8, 16);
  m.Bytes(0x849C6EB0u, weight, 16);
  for (int k = 0; k < 4; ++k) {
    m.W32(0x843A35A0u + 4 * k, 0x80000000u);                // the dot product's sign
    m.W32(0x843A3A40u + 4 * k, k == 3 ? 0xFFFFFFFFu : 0u);  // the position's w from the vertex's own
  }
  if (!as_taken) {   // other controls: the kernels do something else with them, and the natives must decline
    uint8_t other[16];
    for (int t = 0; t < 4; ++t) {
      for (uint8_t& o : other) o = uint8_t(R(32));
      m.Bytes(t == 0 ? 0x843A3730u : t == 1 ? 0x843A3640u : t == 2 ? 0x843A3840u : 0x849C6EB0u, other, 16);
    }
  }
}

struct Stats {
  uint64_t calls = 0, vertices = 0, different = 0, native_calls = 0, declined = 0, nan_only = 0;
};

#if defined(__aarch64__)
uint64_t FloatMode() {
  uint64_t v;
  __asm__("mrs %0, fpcr" : "=r"(v));
  return v;
}
void SetFloatMode(uint64_t v) { __asm__("msr fpcr, %0" : : "r"(v)); }
#else
uint64_t FloatMode() { return simde_mm_getcsr() & ~0x3Fu; }   // without the sticky exception flags
void SetFloatMode(uint64_t v) { simde_mm_setcsr(uint32_t(v)); }
#endif

bool IsNan(uint32_t w) { return (w & 0x7F800000u) == 0x7F800000u && (w & 0x007FFFFFu); }
uint32_t Get32(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}
// The vertices of a call by the rule above: the first that differs, or `count`.
uint32_t FirstDifferent(const uint8_t* a, const uint8_t* b, uint32_t count, bool payloads, Stats& st) {
  for (uint32_t v = 0; v < count; ++v, a += 24, b += 24) {
    if (memcmp(a, b, 24) == 0) continue;
    bool nan_position = false;
    for (int w = 0; w < 4; ++w) {
      const uint32_t x = Get32(a + 4 * w), y = Get32(b + 4 * w);
      nan_position |= IsNan(x) || IsNan(y);
      if (x == y) continue;
      if (!(IsNan(x) && IsNan(y))) return v;
      if (!payloads && (x ^ y) != 0x80000000u) return v;
    }
    // (With payloads the fourth lane of a normal or tangent can be a NaN where the position's is the vertex's own w.)
    const uint32_t mask = payloads ? 0x3FFFFFFFu : 0xFFFFFFFFu;
    for (int w = 4; w < 6; ++w)
      if (((Get32(a + 4 * w) ^ Get32(b + 4 * w)) & mask) && !(payloads && nan_position)) return v;
    ++st.nan_only;
  }
  return count;
}

// aw-nx (2026-12-01, aw_gpu_skin): the GPU's kernels (app/src/renut_engine/gpu/shaders/host/aw_skin_kernels.hlsli and
// aw_skin_ops.hlsli, the text aw_skin_cs.hlsl includes) run here as C++ for one vertex at a time, from the same guest
// memory, against what the natives wrote. A multiply-add and the reciprocal square root are this build's (fused and
// the NEON estimate with the Switch build's definitions), so the results are the natives' bit for bit by the rule
// above; on the GPU those two operations are the GPU's own.
namespace shader {
using uint = uint32_t;
const uint8_t* g_mem = nullptr;
float asfloat(uint v) { return std::bit_cast<float>(v); }
uint asuint(float v) { return std::bit_cast<uint>(v); }
float mad(float a, float b, float c) {
  return std::bit_cast<float>(uint(simde_mm_cvtsi128_si32(simde_mm_castps_si128(
      REX_VMADDFP(simde_mm_set1_ps(a), simde_mm_set1_ps(b), simde_mm_set1_ps(c))))));
}
float rsqrt(float a) {
  return std::bit_cast<float>(uint(simde_mm_cvtsi128_si32(simde_mm_castps_si128(REX_VRSQRTEFP(simde_mm_set1_ps(a))))));
}
struct AwSkinIn {
  uint sv0, sv1, sh0, sh1, sh2, sh3, sc0, sc1, sc2, sc3, ta0, ta1, ta2, ta3, tb0, tb1, tb2, tb3, blend, bones;
};
struct AwSkinOut {
  uint x, y, z, w, p0, p1;
};
uint Be16(uint address) { return uint(g_mem[address]) << 8 | g_mem[address + 1]; }
uint Be32(uint address) { return Be16(address) << 16 | Be16(address + 2); }
uint AwWeight(AwSkinIn i, uint k) { return Be16(i.blend + k); }
uint AwBone(AwSkinIn i, uint k, uint shift, uint row, uint lane) {
  return Be32(((i.bones + (Be16(i.blend + k) >> shift) + row) & ~15u) + 4u * (3u - lane));
}
#define AW_PRECISE
#define AW_MAD(a, b, c) mad(a, b, c)
#include "../app/src/renut_engine/gpu/shaders/host/aw_skin_ops.hlsli"
#include "../app/src/renut_engine/gpu/shaders/host/aw_skin_kernels.hlsli"

// aw_skin_cs.hlsl's main for vertex `v` of a kernel call, the 24 guest bytes written to `out`.
void Vertex(uint kind, uint src, uint stride, uint blend, uint scale, uint bones, uint v, uint8_t* out) {
  const uint p = src + v * stride;
  const uint word0 = Be32(p), word1 = Be32(p + 4);
  AwSkinIn i;
  i.sv0 = Be32(p + 12);
  i.sv1 = Be32(p + 8);
  i.sh0 = uint(int(word1 << 16) >> 16);
  i.sh1 = uint(int(word1) >> 16);
  i.sh2 = uint(int(word0 << 16) >> 16);
  i.sh3 = uint(int(word0) >> 16);
  i.sc0 = Be32(scale + 12);
  i.sc1 = Be32(scale + 8);
  i.sc2 = Be32(scale + 4);
  i.sc3 = Be32(scale);
  i.ta0 = Be32(0x843A35A0u + 12); i.ta1 = Be32(0x843A35A0u + 8); i.ta2 = Be32(0x843A35A0u + 4); i.ta3 = Be32(0x843A35A0u);
  i.tb0 = Be32(0x843A3A40u + 12); i.tb1 = Be32(0x843A3A40u + 8); i.tb2 = Be32(0x843A3A40u + 4); i.tb3 = Be32(0x843A3A40u);
  i.blend = blend + v * (2u + 4u * kind);
  i.bones = bones;
  const AwSkinOut o = kind == 0 ? AwSkin1(i) : kind == 1 ? AwSkin2(i) : kind == 2 ? AwSkin3(i) : AwSkin4(i);
  const uint words[6] = {o.x, o.y, o.z, o.w, o.p0, o.p1};
  for (int w = 0; w < 6; ++w) {
    const uint be = __builtin_bswap32(words[w]);
    memcpy(out + 4 * w, &be, 4);
  }
}
}  // namespace shader
bool g_shader_compare = false;
uint64_t g_shader_vertices = 0, g_shader_different = 0;

void Call(Pair& m, Stats& st, int mode) {
  // mode 0: plain bones; 1: hostile; 2: plain with the output not aligned; 3: NaN payloads
  uint32_t counts[4];
  uint32_t total = 0;
  for (uint32_t& c : counts) {
    const uint32_t kind = R(8);
    c = kind < 2 ? 0 : kind == 7 && R(8) == 0 ? 200 + R(300) : R(68);
    total += c;
  }
  const uint32_t flags = uint32_t(g_rng()) & 0xFFFF;   // sub_825E2698: the stride (20, 24 or 32) from bits 0 to 4
  const uint32_t stride = !(flags & 4) ? 32 : (flags & 0x10) ? 24 : (flags & 3) ? 20 : 24;
  const uint32_t src = kSrc + R(64), blend = kBlend + 2 * R(32);
  const uint32_t out = kOut + (mode == 2 ? 4 + 4 * R(3) : 0) + 16 * R(256);
  const uint32_t verts_room = total + 8;
  std::vector<uint8_t> buf(size_t(verts_room) * stride + 64);
  for (size_t i = 0; i + 4 <= buf.size(); i += 4) {
    const uint32_t w = (i % stride) == 8 || (i % stride) == 12 ? PackedWord() : uint32_t(g_rng());
    memcpy(&buf[i], &w, 4);
  }
  m.Bytes(src, buf.data(), buf.size());
  buf.assign(size_t(verts_room) * 14 + 64, 0);
  for (uint8_t& x : buf) x = uint8_t(g_rng());
  m.Bytes(blend, buf.data(), buf.size());
  for (uint32_t table : {kMatrices, kQuats}) {
    for (uint32_t at = 0; at < kBoneBytes; at += 4) {
      uint32_t w;
      if ((mode == 1 || mode == 3) && R(3) == 0) {
        w = HostileFloat(mode == 3);
      } else if (table == kQuats && (at & 16) == 0) {
        w = PlainFloat(1.0f);    // a rotation's words
      } else {
        w = PlainFloat(R(4) == 0 ? 4096.0f : 64.0f);
      }
      m.W32(table + at, w);
    }
  }
  m.W16(kSurf + 0, uint16_t(flags));
  for (int k = 0; k < 4; ++k) m.W16(kSurf + 8 + 2 * k, uint16_t(counts[k]));
  m.W32(kSurf + 92, blend);
  m.W32(kSurf + 136, (mode == 1 || mode == 3) && R(4) == 0 ? HostileFloat(mode == 3) : PlainFloat(R(2) ? 1.0f / 64 : 2.0f));
  m.Fill(out - 256, size_t(total + 16) * 24 + 512, 0xA5);
  m.Fill(kStack - 1024, 1024 + 64, 0x5A);
  m.Fill(0, 0x100000, 1);   // the store cards, all pending

  PPCContext ca{}, cb{};
  for (PPCContext* c : {&ca, &cb}) {
    c->r1.u64 = kStack;
    c->r3.u64 = src;
    c->r4.u64 = kSurf;
    c->r5.u64 = kMatrices;
    c->r6.u64 = kQuats;
    c->r7.u64 = out;
    c->lr = 0x82000000u;
    c->fpscr.InitHost();
  }
  const uint64_t mode_before = FloatMode();
  ::banjo::hot::Fast fast;
  banjo::hand::awskin::g_on = false;
  banjo::hot::n_825BB460::f_sub_825BB460(ca, m.a.base, fast);
  const uint64_t mode_a = FloatMode();
  SetFloatMode(mode_before);
  banjo::hand::awskin::g_on = true;
  const uint64_t before = banjo::hand::awskin::g_calls.load();
  banjo::hot::n_825BB460::f_sub_825BB460(cb, m.b.base, fast);
  const uint64_t mode_b = FloatMode();
  SetFloatMode(mode_before);
  st.native_calls += banjo::hand::awskin::g_calls.load() - before;
  if (g_shader_compare) {
    // The four kernel calls as sub_825BB460 makes them (its stride from the surface's flags, the scale on its stack:
    // four copies of the surface's float), each vertex by the shader's kernels, in the mode the natives left. A
    // kernel's loop works in pairs (the two-bone one in fours and a pair), so it writes up to one vertex past its
    // count, and the two-bone one a vertex less for a count of 4n + 3: the vertices it does write are compared.
    const uint8_t* const cpu = m.b.base + out;
    std::vector<uint8_t> gpu(cpu, cpu + size_t(total) * 24);
    uint8_t scale_bytes[16];
    for (int k = 0; k < 4; ++k) memcpy(scale_bytes + 4 * k, m.b.base + kSurf + 136, 4);
    memcpy(m.b.base + kStack - 2048, scale_bytes, 16);
    shader::g_mem = m.b.base;
    SetFloatMode(mode_b);
    uint32_t done = 0, blend_at = blend;
    for (uint32_t kind = 0; kind < 4; ++kind) {
      const uint32_t n = counts[kind];
      const uint32_t written = kind == 1 ? std::min(n, (n & ~3u) + ((n & 3u) ? 2u : 0u)) : n;
      // A kernel whose output is not on a 16-byte line (an odd number of vertices before it) stores every pair from
      // the line's start: 8 bytes early, over the packed words of the vertex before. Such a call is left to the CPU
      // (aw_gpu_skin.cpp Take), and the packed words it writes over are not compared.
      if (((out + done * 24) & 15u) == 0) {
        for (uint32_t v = 0; v < written; ++v)
          shader::Vertex(kind, src + done * stride, stride, blend_at, kStack - 2048, kind == 0 ? kMatrices : kQuats, v,
                         gpu.data() + size_t(done + v) * 24);
        g_shader_vertices += written;
      }
      done += n;
      blend_at += n * (2 + 4 * kind);
      if (done && done < total && ((out + done * 24) & 15u) == 8)
        memcpy(gpu.data() + size_t(done) * 24 - 8, cpu + size_t(done) * 24 - 8, 8);
    }
    SetFloatMode(mode_before);
    Stats ignored;
    if (const uint32_t v = FirstDifferent(gpu.data(), cpu, total, mode == 3, ignored); v != total) {
      if (g_shader_different++ < 8) {
        printf("SHADER DIFFERENT vertex %u of %u:", v, total);
        for (int w = 0; w < 6; ++w) printf(" %08X/%08X", Get32(gpu.data() + 24 * v + 4 * w), Get32(cpu + 24 * v + 4 * w));
        printf(" (shader/native); counts %u %u %u %u, stride %u, mode %d\n", counts[0], counts[1], counts[2], counts[3],
               stride, mode);
      }
    }
  }

  bool same = mode_a == mode_b && memcmp(&ca.fpscr, &cb.fpscr, sizeof(ca.fpscr)) == 0;
  struct Span {
    uint32_t at;
    size_t n;
    const char* what;
  };
  // sub_825BB460 puts each kernel's vertices behind the one before: `total` of them, and one more where a kernel's
  // count is odd and the next kernel's (or nothing) does not write over it.
  const uint32_t written = total + 4;
  if (const uint32_t v = FirstDifferent(m.a.base + out, m.b.base + out, written, mode == 3, st); v != written) {
    same = false;
    if (st.different < 8) {
      printf("DIFFERENT vertex %u of %u:", v, total);
      for (int w = 0; w < 6; ++w) printf(" %08X/%08X", Get32(m.a.base + out + 24 * v + 4 * w), Get32(m.b.base + out + 24 * v + 4 * w));
      printf(" (copy/native); counts %u %u %u %u, stride %u, out %08X, mode %d\n", counts[0], counts[1], counts[2],
             counts[3], stride, out, mode);
    }
  }
  const Span spans[] = {{out - 256, 256, "before the vertices"}, {out + written * 24, 256, "after the vertices"},
                        {kStack - 1024, 1024 + 64, "stack"},
                        {0, 0x100000, "cards"},       {src, size_t(verts_room) * stride + 64, "source"},
                        {blend, size_t(verts_room) * 14 + 64, "blend"}, {kMatrices, kBoneBytes, "matrices"},
                        {kQuats, kBoneBytes, "quaternions"},            {kSurf, 256, "surface"}};
  for (const Span& s : spans) {
    if (memcmp(m.a.base + s.at, m.b.base + s.at, s.n) == 0) continue;
    same = false;
    if (st.different < 8) {
      size_t i = 0;
      while (m.a.base[s.at + i] == m.b.base[s.at + i]) ++i;
      i &= ~size_t(3);
      printf("DIFFERENT %s at %08X (+%zu): copy %02X%02X%02X%02X native %02X%02X%02X%02X; counts %u %u %u %u, stride %u, "
             "out %08X, mode %d\n", s.what, uint32_t(s.at + i), i, m.a.base[s.at + i], m.a.base[s.at + i + 1],
             m.a.base[s.at + i + 2], m.a.base[s.at + i + 3], m.b.base[s.at + i], m.b.base[s.at + i + 1],
             m.b.base[s.at + i + 2], m.b.base[s.at + i + 3], counts[0], counts[1], counts[2], counts[3], stride, out, mode);
    }
  }
  if (!same && st.different < 8 && (mode_a != mode_b)) printf("DIFFERENT float mode %" PRIx64 " %" PRIx64 "\n", mode_a, mode_b);
  ++st.calls;
  st.vertices += total;
  st.different += !same;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    fprintf(stderr, "test_aw_skin <renut_image.bin> [calls] [seed]\n");
    return 2;
  }
  const uint64_t calls = argc > 2 ? strtoull(argv[2], nullptr, 0) : 20000;
  g_rng.seed(argc > 3 ? strtoull(argv[3], nullptr, 0) : 20261201);
  Pair m;
  m.a.Map();
  m.b.Map();
  FILE* f = fopen(argv[1], "rb");
  if (!f) {
    perror(argv[1]);
    return 2;
  }
  std::vector<uint8_t> image(0x2D90000);
  const size_t got = fread(image.data(), 1, image.size(), f);
  fclose(f);
  m.Bytes(0x82000000u, image.data(), got);   // the read-only constants the kernels load

  int bad = 0;
  static const char* const names[] = {"plain bones", "hostile floats", "output not aligned", "NaN payloads"};
  for (int mode = 0; mode < 4; ++mode) {
    Tables(m, true);
    g_shader_compare = true;
    Stats st;
    const uint64_t d0 = banjo::hand::awskin::g_declined.load(), v0 = banjo::hand::awskin::g_vertices.load();
    for (uint64_t i = 0; i < (mode == 2 ? calls / 8 : calls); ++i) Call(m, st, mode);
    printf("%s: %" PRIu64 " calls, %" PRIu64 " vertices, %" PRIu64 " kernel calls by the natives (%" PRIu64
           " vertices), %" PRIu64 " declined; %" PRIu64 " vertices with a NaN of another sign%s, %" PRIu64
           " calls different\n", names[mode], st.calls, st.vertices, st.native_calls,
           banjo::hand::awskin::g_vertices.load() - v0, banjo::hand::awskin::g_declined.load() - d0, st.nan_only,
           mode == 3 ? " or payload" : "", st.different);
    bad += st.different != 0;
    // (A kernel behind an odd number of vertices has its output 8 bytes off a 16-byte line: declined, as it should.)
    if (st.native_calls == 0) {
      printf("the natives took no call\n");
      bad = 1;
    }
  }
  g_shader_compare = false;
  printf("the GPU's kernels (aw_skin_kernels.hlsli as C++) against the natives: %" PRIu64 " vertices, %" PRIu64
         " calls different\n", g_shader_vertices, g_shader_different);
  bad += g_shader_different != 0 || g_shader_vertices == 0;
  {  // other bytes in the tables: every call declined, the copies' results either way
    Tables(m, false);
    Stats st;
    for (uint64_t i = 0; i < calls / 8; ++i) Call(m, st, 0);
    printf("other table bytes: %" PRIu64 " calls, %" PRIu64 " kernel calls by the natives, %" PRIu64 " calls different\n",
           st.calls, st.native_calls, st.different);
    bad += st.different != 0 || st.native_calls != 0;
  }
  printf(bad ? "FAILED\n" : "the natives' results are the copies' in every call\n");
  return bad ? 1 : 0;
}
