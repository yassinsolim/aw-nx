// aw-nx (2026-11-30): render/vertex_format.cpp's fused conversion loops (aw_renut_fused_convert) against the loops they
// replace, byte for byte. The file itself is compiled, with the few headers it names stubbed
// (tools/test_stubs/vertex_format); an AArch64 build run on the PC under qemu-user, and a host build for the scalar forms:
//   R=<the tree>; I="-I$R/tools/test_stubs/vertex_format -I$R/tools/test_stubs -I$R/app/src -I$R/sdk/include
//     -I$R/sdk/thirdparty/fmt/include -I$R/app/thirdparty/reblue-XenosRecomp/XenosRecomp"
//   aarch64-linux-gnu-g++ -std=c++23 -O2 -static -DFMT_HEADER_ONLY $I tools/test_vertex_convert.cpp
//     app/src/renut_engine/gpu/render/vertex_format.cpp -o /tmp/tvc && qemu-aarch64-static /tmp/tvc
//   g++ -std=c++23 -O2 -DFMT_HEADER_ONLY $I ... -o /tmp/tvc_host && /tmp/tvc_host
// Compared: every declaration type the layout builder handles (each format, signed and unsigned, integer and normalised,
// the swizzles D3D binds and a few others), alone and mixed in streams shaped like the game's (the forms the census of
// a Seoul run names are listed first), in every endian mode, at guest strides with and without padding, for 0 to 4,099
// vertices (the loops' tails), over random words and over words that hold every value of each packed component, the
// half floats' infinities and NaNs and the single floats' (the finite rule). The destination is checked past its end.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "renut_engine/gpu/banjo_renut_tuning.h"
#include "renut_engine/gpu/render/vertex_format.h"

using namespace renut::gpu;

namespace {

// D3DDECLTYPE bits (vertex_format.h, DeclType).
constexpr u32 Type(u32 format, u32 data_endian, bool is_signed, bool is_integer, u32 s0, u32 s1, u32 s2, u32 s3) {
  return format | data_endian << 6 | (is_signed ? 1u << 8 : 0u) | (is_integer ? 1u << 9 : 0u) | s0 << 10 | s1 << 13 |
         s2 << 16 | s3 << 19;
}

struct Format {
  u32 format, dwords, components;
  bool is_float;
};
constexpr Format kFormats[] = {
    {6, 1, 4, false},  {7, 1, 4, false},  {16, 1, 3, false}, {17, 1, 3, false}, {25, 1, 2, false},
    {26, 2, 4, false}, {31, 1, 2, true},  {32, 2, 4, true},  {33, 1, 1, false}, {34, 2, 2, false},
    {35, 4, 4, false}, {36, 1, 1, true},  {37, 2, 2, true},  {38, 4, 4, true},  {57, 3, 3, true},
};

struct Element {
  u32 type, offset, dwords;
};

std::mt19937 g_rng(0x5EED);
uint64_t g_cases = 0, g_vertices = 0, g_failures = 0;
uint64_t g_piece_cases = 0, g_narrow_cases = 0;  // aw-nx (2026-12-01)

u32 EdgeWord(u32 i) {
  static const u32 kEdges[] = {
      0x00000000u, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x7F800001u,
      0x007F8000u, 0x0080FF7Fu, 0x7C007C00u, 0xFC00FC00u, 0x7E007C01u, 0x00017FFFu, 0x80008001u, 0x03FF0400u,
      0x000003FFu, 0x00000200u, 0x000FFC00u, 0x00080000u, 0x3FF00000u, 0x20000000u, 0xC0000000u, 0x40000000u,
      0x80000200u, 0x000007FFu, 0x00000400u, 0xFFC00000u, 0x00200000u, 0x0000803Fu, 0x3F800000u, 0x0000FFFFu,
  };
  return kEdges[i % (sizeof(kEdges) / sizeof(kEdges[0]))];
}

void FillGuest(std::vector<u8> &guest, u32 pass) {
  for (size_t i = 0; i + 4 <= guest.size(); i += 4) {
    u32 w;
    switch (pass) {
    case 0: w = g_rng(); break;
    case 1: w = (g_rng() & 7) == 0 ? EdgeWord(g_rng()) : g_rng(); break;
    case 2: w = u32(i / 4) * 0x00100401u; break;  // every 10 and 11-bit value in each field, in turn
    default: w = EdgeWord(u32(i / 4)); break;
    }
    if (pass == 1 && (g_rng() & 15) == 0)  // the same word byte-swapped: an edge in every endian mode
      w = __builtin_bswap32(w);
    std::memcpy(guest.data() + i, &w, 4);
  }
  for (size_t i = guest.size() & ~size_t(3); i < guest.size(); ++i)
    guest[i] = u8(g_rng());
}

void Run(const std::vector<Element> &elements, u32 guest_stride, const char *name) {
  std::vector<GuestVertexElement> decl;
  for (const Element &e : elements) {
    GuestVertexElement g{};
    g.Stream = 0;
    g.Offset = uint16_t(e.offset);
    g.Type = e.type;
    g.Usage = 5;  // TEXCOORD n: a location each
    g.UsageIndex = u8(decl.size());
    decl.push_back(g);
  }
  const HostVertexLayout layout = BuildHostVertexLayout(decl.data(), u32(decl.size()));
  const HostVertexStream &hs = layout.streams[0];
  if (!hs.used || !hs.host_stride)
    return;
  static const u32 kCounts[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 33, 100, 205, 1023, 4099};
  constexpr size_t kGuard = 64;
  // aw-nx (2026-12-01, aw_renut_wide_first): the narrow partner of a wide stream, by render/draw.cpp's rule.
  const auto lead = [](const HostVertexElement &e) {
    return e.conversion == ElementConversion::Copy32 && !e.swap_halves && e.host_size == 16 && e.host_offset == 0;
  };
  const HostVertexLayout narrow_layout = BuildHostVertexLayout(decl.data(), 1);
  const HostVertexStream *narrow = nullptr;
  if (hs.elements.size() >= 2 && hs.elements.size() <= 3 && hs.host_stride == 16 * hs.elements.size() &&
      lead(hs.elements[0]) && narrow_layout.streams[0].used && narrow_layout.streams[0].elements.size() == 1 &&
      narrow_layout.streams[0].host_stride == 16 && lead(narrow_layout.streams[0].elements[0]) &&
      narrow_layout.streams[0].elements[0].guest_offset == hs.elements[0].guest_offset)
    narrow = &narrow_layout.streams[0];
  for (u32 endian = 0; endian < 4; ++endian) {
    for (u32 count : kCounts) {
      for (u32 pass = 0; pass < 4; ++pass) {
        if (count > 1023 && pass > 1)
          continue;
        // The last vertex ends at the buffer's end (its padding is not there): a loop reading past it faults or reads
        // the guard, which differs between the two runs.
        std::vector<u8> guest(size_t(count) * guest_stride + 16);
        FillGuest(guest, pass);
        std::vector<u8> a(size_t(count) * hs.host_stride + kGuard, 0xA5), b(a.size(), 0xA5);
        banjo::renut_gpu::g_test_fused = false;
        ConvertVertices(hs, guest.data(), guest_stride, count, endian, a.data());
        banjo::renut_gpu::g_test_fused = true;
        ConvertVertices(hs, guest.data(), guest_stride, count, endian, b.data());
        ++g_cases;
        g_vertices += count;
        if (std::memcmp(a.data(), b.data(), a.size()) != 0) {
          size_t at = 0;
          while (a[at] == b[at])
            ++at;
          if (g_failures++ < 20)
            std::printf("DIFFERENT: %s, guest stride %u, host stride %u, endian %u, %u vertices, pass %u: byte %zu "
                        "(vertex %zu, host offset %zu): %02X against %02X\n",
                        name, guest_stride, hs.host_stride, endian, count, pass, at, at / hs.host_stride,
                        at % hs.host_stride, a[at], b[at]);
        }
        // aw-nx (2026-12-01, aw_renut_parallel_fills_kb): the stream in pieces of whole vertices, each by its own call
        // (render/draw.cpp ConvertFillsParallel), against the one call.
        if (count >= 2) {
          std::vector<u8> c(a.size(), 0xA5);
          const u32 cuts[] = {0, 1, count / 3 + 1, count - 1, count};
          for (u32 k = 0; k + 1 < 5; ++k) {
            if (cuts[k + 1] <= cuts[k])
              continue;
            ConvertVertices(hs, guest.data() + size_t(cuts[k]) * guest_stride, guest_stride, cuts[k + 1] - cuts[k],
                            endian, c.data() + size_t(cuts[k]) * hs.host_stride);
          }
          ++g_piece_cases;
          if (std::memcmp(b.data(), c.data(), b.size()) != 0 && g_failures++ < 20)
            std::printf("DIFFERENT in pieces: %s, guest stride %u, endian %u, %u vertices, pass %u\n", name,
                        guest_stride, endian, count, pass);
        }
        // aw-nx (2026-12-01, aw_renut_wide_first): the declaration of the first element alone (a float4 copied to a
        // 16-byte host vertex) against the first 16 bytes of each vertex of the whole stream's conversion.
        if (narrow && count) {
          std::vector<u8> n(size_t(count) * 16 + kGuard, 0xA5);
          ConvertVertices(*narrow, guest.data(), guest_stride, count, endian, n.data());
          ++g_narrow_cases;
          bool same = true;
          for (u32 v = 0; v < count && same; ++v)
            same = std::memcmp(n.data() + size_t(v) * 16, b.data() + size_t(v) * hs.host_stride, 16) == 0;
          if (!same && g_failures++ < 20)
            std::printf("DIFFERENT narrow against wide: %s, guest stride %u, endian %u, %u vertices, pass %u\n", name,
                        guest_stride, endian, count, pass);
        }
      }
    }
  }
}

// aw-nx (2026-12-01, aw_renut_packed_normals): the same declaration with the key on. Every other element's bytes are
// the same; a packed element's host word, decoded as the GPU decodes a normalized 10_10_10_2 attribute (signed:
// v / 511 not under -1; unsigned: v / 1023; the 2-bit w likewise), is the four floats the key-off conversion wrote.
uint64_t g_packed_cases = 0, g_packed_elements = 0;
void RunPacked(const std::vector<Element> &elements, u32 guest_stride, const char *name) {
  std::vector<GuestVertexElement> decl;
  for (const Element &e : elements) {
    GuestVertexElement g{};
    g.Stream = 0;
    g.Offset = uint16_t(e.offset);
    g.Type = e.type;
    g.Usage = 5;
    g.UsageIndex = u8(decl.size());
    decl.push_back(g);
  }
  banjo::renut_gpu::g_test_packed = false;
  const HostVertexLayout off = BuildHostVertexLayout(decl.data(), u32(decl.size()));
  banjo::renut_gpu::g_test_packed = true;
  const HostVertexLayout on = BuildHostVertexLayout(decl.data(), u32(decl.size()));
  banjo::renut_gpu::g_test_packed = false;
  const HostVertexStream &a = off.streams[0], &b = on.streams[0];
  if (!a.used || !a.host_stride || a.elements.size() != b.elements.size())
    return;
  bool any = false;
  for (const HostVertexElement &e : b.elements)
    any |= e.host_format == plume::RenderFormat::R10G10B10A2_SNORM || e.host_format == plume::RenderFormat::R10G10B10A2_UNORM;
  if (!any)
    return;
  static const u32 kCounts[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 33, 100, 205, 1023, 4099};
  constexpr size_t kGuard = 64;
  for (u32 endian = 0; endian < 4; ++endian) {
    for (u32 count : kCounts) {
      for (u32 pass = 0; pass < 4; ++pass) {
        if (count > 1023 && pass > 1)
          continue;
        std::vector<u8> guest(size_t(count) * guest_stride + 16);
        FillGuest(guest, pass);
        std::vector<u8> x(size_t(count) * a.host_stride + kGuard, 0xA5), y(size_t(count) * b.host_stride + kGuard, 0xA5);
        banjo::renut_gpu::g_test_fused = true;
        ConvertVertices(a, guest.data(), guest_stride, count, endian, x.data());
        ConvertVertices(b, guest.data(), guest_stride, count, endian, y.data());
        ++g_packed_cases;
        bool same = true;
        for (size_t i = 0; i < kGuard; ++i)
          same &= y[size_t(count) * b.host_stride + i] == 0xA5;
        for (u32 v = 0; v < count && same; ++v) {
          for (size_t i = 0; i < a.elements.size() && same; ++i) {
            const HostVertexElement &ea = a.elements[i], &eb = b.elements[i];
            const u8 *pa = x.data() + size_t(v) * a.host_stride + ea.host_offset;
            const u8 *pb = y.data() + size_t(v) * b.host_stride + eb.host_offset;
            const bool is_signed = eb.host_format == plume::RenderFormat::R10G10B10A2_SNORM;
            if (!is_signed && eb.host_format != plume::RenderFormat::R10G10B10A2_UNORM) {
              same = ea.host_size == eb.host_size && std::memcmp(pa, pb, ea.host_size) == 0;
              continue;
            }
            u32 w;
            std::memcpy(&w, pb, 4);
            float f[4];
            for (u32 c = 0; c < 4; ++c) {
              const u32 bits = c < 3 ? 10 : 2, raw = (w >> (10 * c)) & ((1u << bits) - 1u);
              if (is_signed) {
                const int32_t value = int32_t(raw << (32 - bits)) >> (32 - bits);
                const float q = float(value) / float((1u << (bits - 1)) - 1u);
                f[c] = q < -1.0f ? -1.0f : q;
              } else {
                f[c] = float(raw) / float((1u << bits) - 1u);
              }
            }
            ++g_packed_elements;
            same = ea.host_size == 16 && eb.host_size == 4 && std::memcmp(pa, f, 16) == 0;
          }
        }
        if (!same && g_failures++ < 20)
          std::printf("DIFFERENT packed against floats: %s, guest stride %u, endian %u, %u vertices, pass %u\n", name,
                      guest_stride, endian, count, pass);
      }
    }
  }
}

}  // namespace

int main() {
  // The fused forms and their neighbours: a float4 with none, one, two and three 2:10:10:10 elements, the packed w as
  // the format's or replaced by 1 (and other swizzles, which stay on the old path), signed and unsigned, normalised and
  // integer, the packed elements after the position, before it and apart, at strides with and without padding.
  {
    const u32 float4 = Type(38, 2, false, false, 0, 1, 2, 3);
    const u32 w_swizzles[] = {5, 3, 4, 0};
    for (u32 packed_count = 0; packed_count <= 3; ++packed_count) {
      for (u32 mode = 0; mode < 4; ++mode) {
        for (u32 w : w_swizzles) {
          for (u32 shape = 0; shape < 3; ++shape) {
            const u32 packed = Type(7, 2, (mode & 1) != 0, (mode & 2) != 0, 0, 1, shape == 2 && w == 0 ? 1 : 2, w);
            std::vector<Element> elements;
            u32 stride;
            if (shape == 1) {  // the packed elements first in memory, the position still the first element
              elements.push_back({float4, packed_count * 4, 4});
              for (u32 i = 0; i < packed_count; ++i)
                elements.push_back({packed, i * 4, 1});
              stride = 16 + packed_count * 4;
            } else {
              elements.push_back({float4, 0, 4});
              for (u32 i = 0; i < packed_count; ++i)
                elements.push_back({packed, 16 + i * (shape == 2 ? 8u : 4u), 1});
              stride = 16 + packed_count * (shape == 2 ? 8u : 4u);
            }
            char name[96];
            std::snprintf(name, sizeof(name), "float4 + %u packed (type %08X, shape %u)", packed_count, packed, shape);
            Run(elements, stride, name);
            Run(elements, stride + 8, name);
            RunPacked(elements, stride, name);
            RunPacked(elements, stride + 8, name);
            // The second packed element of another mode than the first.
            if (packed_count == 2) {
              elements[2].type = Type(7, 2, (mode & 1) == 0, (mode & 2) != 0, 0, 1, 2, w == 5 ? 3 : 5);
              Run(elements, stride, name);
            }
          }
        }
      }
    }
  }
  // Every type alone.
  for (const Format &f : kFormats) {
    for (u32 sign = 0; sign < 2; ++sign) {
      for (u32 integer = 0; integer < 2; ++integer) {
        if (f.is_float && (sign || integer))
          continue;
        const u32 c = f.components;
        auto native = [&](u32 i) { return i < c ? i : (i == 3 ? 5u : 4u); };
        const u32 swizzles[][4] = {
            {native(0), native(1), native(2), native(3)},  // as the input assembler reads it
            {native(1), native(0), native(3), native(2)},  // each pair exchanged
            {2, 1, 0, 3},                                  // D3DCOLOR
            {0, 1, 2, 5},                                  // xyz1
            {3, 2, 1, 0},
            {0, 0, 4, 5},
            {1, 5, 4, 0},
        };
        for (const auto &s : swizzles) {
          for (u32 data_endian : {1u, 2u}) {
            const u32 type = Type(f.format, data_endian, sign != 0, integer != 0, s[0], s[1], s[2], s[3]);
            char name[96];
            std::snprintf(name, sizeof(name), "format %u type %08X", f.format, type);
            Run({{type, 0, f.dwords}}, f.dwords * 4, name);
            Run({{type, 4, f.dwords}}, f.dwords * 4 + 12, name);
          }
        }
      }
    }
  }
  // Streams of several elements: random picks, at tight and padded strides, in and out of offset order.
  for (u32 n = 0; n < 600; ++n) {
    std::vector<Element> elements;
    u32 offset = (g_rng() & 3) == 0 ? 4 : 0;
    const u32 count = 1 + g_rng() % 7;
    for (u32 i = 0; i < count; ++i) {
      const Format &f = kFormats[g_rng() % (sizeof(kFormats) / sizeof(kFormats[0]))];
      const u32 c = f.components;
      auto native = [&](u32 k) { return k < c ? k : (k == 3 ? 5u : 4u); };
      const u32 kind = g_rng() % 6;
      u32 s[4] = {native(0), native(1), native(2), native(3)};
      if (kind == 1) {
        s[0] = native(1), s[1] = native(0), s[2] = native(3), s[3] = native(2);
      } else if (kind == 2) {
        s[0] = 2, s[1] = 1, s[2] = 0, s[3] = 3;
      } else if (kind == 3) {
        for (u32 &v : s)
          v = g_rng() % 6;
      }
      const bool is_signed = !f.is_float && (g_rng() & 1), is_integer = !f.is_float && (g_rng() & 3) == 0;
      elements.push_back({Type(f.format, 1 + (g_rng() & 1), is_signed, is_integer, s[0], s[1], s[2], s[3]), offset,
                          f.dwords});
      offset += f.dwords * 4 + ((g_rng() & 7) == 0 ? 4 : 0);
    }
    if (g_rng() & 1)
      std::swap(elements.front(), elements.back());
    char name[32];
    std::snprintf(name, sizeof(name), "mixed stream %u", n);
    Run(elements, offset, name);
    RunPacked(elements, offset, name);
    Run(elements, offset + 4 * (1 + g_rng() % 3), name);
  }
  std::printf("%llu conversions of %llu vertices compared, %llu in pieces, %llu narrow against wide, %llu packed streams "
              "(%llu packed elements decoded against their floats), %llu different\n",
              (unsigned long long)g_cases, (unsigned long long)g_vertices, (unsigned long long)g_piece_cases,
              (unsigned long long)g_narrow_cases, (unsigned long long)g_packed_cases,
              (unsigned long long)g_packed_elements, (unsigned long long)g_failures);
  return g_failures ? 1 : 0;
}
