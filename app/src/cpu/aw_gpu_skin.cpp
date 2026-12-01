// aw-nx (2026-12-01, aw_gpu_skin): see aw_gpu_skin.h.

#include "aw_gpu_skin.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "banjo_hot_common.h"

REXCVAR_DEFINE_BOOL(aw_gpu_skin, false, "Banjo/Enhancements",
                    "Advanced Warfare: the characters' vertices are skinned by the GPU (a compute pass a frame for "
                    "each vertex layout drawn) instead of by the game's four CPU kernels and the renderer's vertex "
                    "conversion. The same picture to a float's last bits (the GPU's own multiply-add and reciprocal "
                    "square root). false: the CPU skins")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(aw_gpu_skin_verify, false, "Banjo/Diagnostics",
                    "Advanced Warfare, with aw_gpu_skin: the CPU skins as well and the renderer reads the GPU's "
                    "vertices back and compares them with the CPU's converted ones (the 10 s line counts vertices over "
                    "the tolerance). Slow: a GPU wait for every compute pass")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

extern std::atomic<uint64_t> g_banjo_game_frames;  // katamari_keys.cpp: game frames swapped

namespace banjo::awgpuskin {
namespace {

constexpr uint32_t kRing = 1u << 14;       // groups kept: about 1,200 a frame in the drop pod
constexpr uint64_t kArena = 8u << 20;      // bone bytes kept
constexpr uint64_t kArenaGuard = 1u << 20;  // a copy this close to being written over is taken as lost
constexpr uint32_t kLeafBits = 13;         // a leaf: 64 KB of guest addresses, an entry for every 8 bytes

struct Slot {
  std::atomic<uint32_t> seq{0};  // odd while its group is written
  Group group;
};
struct Leaf {
  std::atomic<uint64_t> pos[1u << kLeafBits];  // a group's number + 1, or 0
};

std::atomic<bool> g_on{false};
Slot g_ring[kRing];
std::atomic<uint64_t> g_head{0};
std::atomic<Leaf*> g_leaves[1u << 16];
std::unique_ptr<uint8_t[]> g_arena;
std::atomic<uint8_t*> g_arena_ptr{nullptr};
std::atomic<uint64_t> g_arena_head{0};
std::atomic<uint32_t> g_lo{0xFFFFFFFFu}, g_hi{0};
std::atomic<uint64_t> g_render_frame{0};
// The 10 s line's: groups and vertices taken, calls left to the CPU, bone bytes copied and found equal to the last copy.
std::atomic<uint64_t> g_taken{0}, g_vertices{0}, g_declined{0}, g_bone_bytes{0}, g_bone_shared{0}, g_bones_lost{0};

bool KeyVerify() {
  static const bool on = REXCVAR_GET(aw_gpu_skin_verify);
  return on;
}

uint32_t Be16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }

// The run-time tables the kernels permute through hold what tools/aw_skin_soa.py took (as its natives check).
bool TablesAsTaken(uint8_t* base) {
  auto selects = [base](uint32_t table, uint32_t from, uint32_t n, uint32_t first) {
    const uint8_t* t = ::banjo::hot::Raw(base, table);
    for (uint32_t k = 0; k < n; ++k)
      if ((t[from + k] & 0x1Fu) != first + k) return false;
    return true;
  };
  const uint8_t* w = ::banjo::hot::Raw(base, 0x849C6EB0u);
  for (uint32_t i = 0; i < 16; i += 4)
    if (!(w[i] & 0x10u) || !(w[i + 1] & 0x10u) || (w[i + 2] & 0x1Fu) != 0 || (w[i + 3] & 0x1Fu) != 1) return false;
  return selects(0x843A3730u, 0, 12, 0) && selects(0x843A3730u, 12, 4, 0x1C) && selects(0x843A3640u, 8, 8, 0x10) &&
         selects(0x843A3840u, 0, 8, 8);
}

Leaf* LeafOf(uint32_t out, bool make) {
  std::atomic<Leaf*>& at = g_leaves[out >> 16];
  Leaf* leaf = at.load(std::memory_order_acquire);
  if (leaf || !make) return leaf;
  Leaf* fresh = new Leaf();
  if (at.compare_exchange_strong(leaf, fresh, std::memory_order_acq_rel)) return fresh;
  delete fresh;
  return leaf;
}
std::atomic<uint64_t>& Entry(Leaf* leaf, uint32_t out) { return leaf->pos[(out >> 3) & ((1u << kLeafBits) - 1u)]; }

uint8_t* Arena() {
  uint8_t* p = g_arena_ptr.load(std::memory_order_acquire);
  if (p) return p;
  static std::atomic_flag making = ATOMIC_FLAG_INIT;
  while (making.test_and_set(std::memory_order_acquire)) {
  }
  if (!(p = g_arena_ptr.load(std::memory_order_acquire))) {
    g_arena.reset(new uint8_t[kArena]);
    p = g_arena.get();
    g_arena_ptr.store(p, std::memory_order_release);
  }
  making.clear(std::memory_order_release);
  return p;
}

// `bytes` (a multiple of 16) of the arena in one piece.
uint64_t ArenaTake(uint32_t bytes) {
  for (;;) {
    const uint64_t pos = g_arena_head.fetch_add(bytes, std::memory_order_relaxed);
    if (pos % kArena + bytes <= kArena) return pos;
  }
}

bool Fresh(uint32_t stamp, uint64_t frame) { return stamp <= frame && frame - stamp <= 1; }

// A slot's group, whole (not one being written).
bool Read(uint64_t pos, Group& group) {
  Slot& slot = g_ring[pos & (kRing - 1)];
  const uint32_t before = slot.seq.load(std::memory_order_acquire);
  if (before & 1u) return false;
  group = slot.group;
  return slot.seq.load(std::memory_order_acquire) == before && group.pos == pos;
}

}  // namespace

bool KeyOn() {
  static const bool on = REXCVAR_GET(aw_gpu_skin);
  return on;
}
bool Verify() { return KeyVerify(); }
void SetReady(bool ready) {
  g_on.store(ready && KeyOn(), std::memory_order_release);
  if (KeyOn())
    REXLOG_INFO("[aw] aw_gpu_skin: {}{}", ready ? "the GPU skins" : "no compute pipeline: the CPU skins",
                ready && KeyVerify() ? " (aw_gpu_skin_verify: and the CPU, compared)" : "");
}
bool On() { return g_on.load(std::memory_order_relaxed); }

bool Take(uint32_t kind, PPCContext& ctx, uint8_t* base) {
  const uint32_t src = ctx.r3.u32, stride = ctx.r4.u32, blend = ctx.r5.u32, calls_count = ctx.r6.u32;
  const uint32_t scale = ctx.r7.u32 & ~0xFu, bones = ctx.r8.u32, out_va = ctx.r9.u32;
  // The vertices' physical address, as a draw's vertex fetch constant names them (the buffers are physical memory).
  const uint32_t out = out_va & 0x1FFFFFFFu;
  // The two-bone kernel's loop (fours, then one pair) leaves the last vertex of a count of 4n + 3 unwritten.
  const uint32_t count =
      kind == 1 ? std::min(calls_count, (calls_count & ~3u) + ((calls_count & 3u) ? 2u : 0u)) : calls_count;
  thread_local uint32_t checked = 0;
  thread_local bool tables_ok = false;
  if ((checked++ & 1023u) == 0) tables_ok = TablesAsTaken(base);
  Leaf* const leaf = LeafOf(out, true);
  const uint32_t record = 2u + 4u * kind;
  // (An output off a 16-byte line: the kernel's stores are stvx, 8 bytes early. The CPU's, as the natives leave it.)
  if (!tables_ok || out_va < 0xA0000000u || calls_count == 0 || calls_count > 0x8000u || count == 0 || stride < 16u ||
      stride > 0x400u || (stride & 3u) || (out & 15u) || bones < 16u ||
      uint64_t(out) + uint64_t(count) * 24u > 0x1FFFFFFFull ||
      uint64_t(blend) + uint64_t(count) * record > 0xFFFFFFFFull || uint64_t(bones) + 0x10060u > 0xFFFFFFFFull) {
    Entry(leaf, out).store(0, std::memory_order_release);  // the CPU writes these vertices
    g_declined.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  // The bones the vertices name: 16-bit offsets from `bones` (halved for the kernels with weights), each a matrix of
  // four rows (one bone a vertex) or a rotation and a translation (two rows).
  const uint32_t shift = kind ? 1u : 0u, rows = kind ? 32u : 64u;
  uint32_t lo = 0xFFFFu, hi = 0, sig = 0;
  {
    static constexpr uint32_t kBoneAt[4] = {0, 2, 6, 10};
    const uint8_t* p = ::banjo::hot::Raw(base, blend);
    for (uint32_t v = 0; v < count; ++v, p += record) {
      for (uint32_t k = 0; k <= kind; ++k) {
        const uint32_t offset = Be16(p + kBoneAt[k]) >> shift;
        lo = std::min(lo, offset);
        hi = std::max(hi, offset);
        sig = sig * 31u + offset;
      }
    }
    uint32_t head[4];
    std::memcpy(head, ::banjo::hot::Raw(base, src), 16);
    sig ^= head[0] * 0x9E3779B1u ^ head[1] * 0x85EBCA77u ^ head[2] * 0xC2B2AE3Du ^ head[3] * 0x27D4EB2Fu;
  }
  const uint32_t first = (bones + lo) & ~0xFu;
  const uint32_t bytes = (((bones + hi + rows - 16u) & ~0xFu) + 16u) - first;
  // The copy: the thread's last one again when it holds the same bytes (a model's surfaces share their bones).
  struct Last {
    uint32_t first = 0, bytes = 0;
    uint64_t pos = 0;
    bool valid = false;
  };
  thread_local Last last;
  uint8_t* const arena = Arena();
  const uint8_t* const guest = ::banjo::hot::Raw(base, first);
  uint64_t bone_pos;
  if (last.valid && first >= last.first && first + bytes <= last.first + last.bytes &&
      g_arena_head.load(std::memory_order_relaxed) - last.pos < kArena / 2 &&
      std::memcmp(arena + (last.pos + (first - last.first)) % kArena, guest, bytes) == 0) {
    bone_pos = last.pos + (first - last.first);
    g_bone_shared.fetch_add(bytes, std::memory_order_relaxed);
  } else {
    bone_pos = ArenaTake(bytes);
    std::memcpy(arena + bone_pos % kArena, guest, bytes);
    last = {first, bytes, bone_pos, true};
    g_bone_bytes.fetch_add(bytes, std::memory_order_relaxed);
  }

  const uint64_t pos = g_head.fetch_add(1, std::memory_order_relaxed);
  Slot& slot = g_ring[pos & (kRing - 1)];
  slot.seq.fetch_add(1, std::memory_order_acq_rel);
  Group& g = slot.group;
  g.out = out;
  g.stamp = uint32_t(g_banjo_game_frames.load(std::memory_order_relaxed));
  g.src = src;
  g.stride = stride;
  g.blend = blend;
  g.count = count;
  g.kind = kind;
  g.bones = bones;
  g.bone_first = first;
  g.bone_bytes = bytes;
  g.bone_pos = bone_pos;
  g.pos = pos;
  g.sig = sig;
  std::memcpy(g.scale, ::banjo::hot::Raw(base, scale), 16);
  slot.seq.fetch_add(1, std::memory_order_acq_rel);
  Entry(leaf, out).store(pos + 1, std::memory_order_release);

  for (uint32_t seen = g_lo.load(std::memory_order_relaxed);
       out < seen && !g_lo.compare_exchange_weak(seen, out, std::memory_order_relaxed);) {
  }
  const uint32_t end = out + count * 24u;
  for (uint32_t seen = g_hi.load(std::memory_order_relaxed);
       end > seen && !g_hi.compare_exchange_weak(seen, end, std::memory_order_relaxed);) {
  }
  g_taken.fetch_add(1, std::memory_order_relaxed);
  g_vertices.fetch_add(count, std::memory_order_relaxed);
  return !KeyVerify();
}

void SetRenderFrame(uint64_t swaps) { g_render_frame.store(swaps, std::memory_order_relaxed); }

void Window(uint32_t& lo, uint32_t& hi) {
  lo = g_lo.load(std::memory_order_relaxed);
  hi = g_hi.load(std::memory_order_relaxed);
  if (lo > hi) lo = hi = 0;
}

bool Find(uint32_t out, Group& group) {
  Leaf* const leaf = LeafOf(out, false);
  if (!leaf || (out & 7u)) return false;
  const uint64_t entry = Entry(leaf, out).load(std::memory_order_acquire);
  return entry && Read(entry - 1, group) && group.out == out &&
         Fresh(group.stamp, g_render_frame.load(std::memory_order_relaxed));
}

uint32_t Collect(uint32_t lo, uint32_t hi, Group* groups, uint32_t max) {
  const uint64_t head = g_head.load(std::memory_order_acquire);
  const uint64_t frame = g_render_frame.load(std::memory_order_relaxed);
  uint32_t found = 0, stale_run = 0;
  for (uint64_t back = 0; back < kRing && back < head && found < max; ++back) {
    const uint64_t pos = head - 1 - back;
    Group& g = groups[found];
    if (!Read(pos, g)) continue;
    if (g.stamp + 2 <= frame) {
      if (++stale_run >= 256) break;  // the groups before are older still (a thread's own are in order)
      continue;
    }
    stale_run = 0;
    if (!Fresh(g.stamp, frame) || g.out < lo || g.out >= hi) continue;
    Leaf* const leaf = LeafOf(g.out, false);
    if (!leaf || Entry(leaf, g.out).load(std::memory_order_acquire) != pos + 1) continue;  // not the address's newest
    ++found;
  }
  return found;
}

const uint8_t* BoneBytes(const Group& group) {
  const uint8_t* const arena = g_arena_ptr.load(std::memory_order_acquire);
  if (!arena || g_arena_head.load(std::memory_order_relaxed) - group.bone_pos > kArena - kArenaGuard) {
    g_bones_lost.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  return arena + group.bone_pos % kArena;
}

std::string Report() {
  if (!KeyOn()) return {};
  const uint64_t taken = g_taken.exchange(0, std::memory_order_relaxed);
  const uint64_t vertices = g_vertices.exchange(0, std::memory_order_relaxed);
  const uint64_t declined = g_declined.exchange(0, std::memory_order_relaxed);
  const uint64_t copied = g_bone_bytes.exchange(0, std::memory_order_relaxed);
  const uint64_t shared = g_bone_shared.exchange(0, std::memory_order_relaxed);
  return fmt::format("{} kernel calls taken ({} vertices), {} left to the CPU; bones {:.1f} MB copied, {:.1f} MB the "
                     "same as the copy before; {} groups' bones written over before their draw",
                     taken, vertices, declined, double(copied) / 1048576.0, double(shared) / 1048576.0,
                     g_bones_lost.load(std::memory_order_relaxed));
}

}  // namespace banjo::awgpuskin
