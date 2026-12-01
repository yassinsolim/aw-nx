// aw-nx (2026-12-01, aw_gpu_skin): Advanced Warfare's character skinning on the GPU, the CPU side.
//
// The game skins every model surface on its job threads: sub_825BB460 calls up to four kernels (one to four bones a
// vertex), each writing 24-byte vertices into one of two vertex buffers the game fills in turn, a frame each; the
// renderer then converts those vertices to host floats. With the key a kernel call does neither: Take keeps what the
// kernel would read that does not outlive the call (the bones, on the caller's stack; the scale) and the addresses of
// what does (the model's vertices and blend records) as a group, found again by the address its vertices would have
// been written to. The renderer (render/draw.cpp AwGpuSkinStreamsLocked) has aw_skin_cs write the host vertices of a
// frame's groups when a draw binds them.
//
// Whose groups a draw's are: a group carries the count of game frames swapped when it was taken. The draws of a scene
// come at most one Swap after its skinning, and the scene that wrote the same buffer before is two Swaps older, so a
// group is the draw's when the render thread's Swap count is its own or one more (Fresh).
#pragma once

#include <cstdint>
#include <string>

namespace banjo::awgpuskin {

struct Group {
  uint32_t out = 0;         // physical address of the first vertex the kernel would have written (a fetch constant's)
  uint32_t stamp = 0;       // game frames swapped when taken
  uint32_t src = 0;         // guest address of the model's vertices (16 bytes read of each)
  uint32_t stride = 0;
  uint32_t blend = 0;       // guest address of the blend records (2 + 4 * kind bytes a vertex)
  uint32_t count = 0;       // vertices the kernel writes
  uint32_t kind = 0;        // bones a vertex - 1
  uint32_t bones = 0;       // guest address the bones' offsets are from
  uint32_t bone_first = 0;  // guest address of the first byte kept (a 16-byte line)
  uint32_t bone_bytes = 0;
  uint64_t bone_pos = 0;    // where the kept bytes are (BoneBytes)
  uint64_t pos = 0;         // the group's own number
  uint32_t sig = 0;         // of the bone offsets and the first vertex: a model's data replaced at the same address
  uint8_t scale[16] = {};   // the 16 bytes the kernel's lvx reads at its r7
};

// aw_gpu_skin, and the renderer has its pipeline (SetReady).
bool On();
// aw_gpu_skin_verify: groups are taken and the CPU skins too; the renderer compares the GPU's vertices with the CPU's.
bool Verify();
bool KeyOn();
void SetReady(bool ready);

// The render thread's Swap count (the frame lambda of D3DDevice_Swap sets it before the next frame's draws).
void SetRenderFrame(uint64_t swaps);
// The addresses every group so far lies in (lo inclusive, hi exclusive; 0, 0 with none): a draw's cheap first test.
void Window(uint32_t& lo, uint32_t& hi);
// The fresh group whose first vertex is at `out`.
bool Find(uint32_t out, Group& group);
// The fresh groups with lo <= out < hi, each address's newest; returns how many (at most `max`).
uint32_t Collect(uint32_t lo, uint32_t hi, Group* groups, uint32_t max);
// A group's kept bone bytes, or null when they have been written over since.
const uint8_t* BoneBytes(const Group& group);
// The 10 s line; empty with the key off.
std::string Report();

}  // namespace banjo::awgpuskin
