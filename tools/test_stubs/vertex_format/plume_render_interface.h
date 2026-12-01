// aw-nx tools/test_vertex_convert.cpp: the little of plume that render/vertex_format.{h,cpp} name.
#pragma once
#include <cstdint>
namespace plume {
enum class RenderFormat {
  UNKNOWN, R32_FLOAT, R32G32_FLOAT, R32G32B32_FLOAT, R32G32B32A32_FLOAT, R16G16_FLOAT, R16G16B16A16_FLOAT,
  R16G16_SNORM, R16G16_UNORM, R16G16B16A16_SNORM, R16G16B16A16_UNORM, R8G8B8A8_SNORM, R8G8B8A8_UNORM, B8G8R8A8_UNORM,
  R10G10B10A2_UNORM, R10G10B10A2_SNORM,
};
struct RenderInputElement {
  const char *semanticName;
  uint32_t semanticIndex, location;
  RenderFormat format;
  uint32_t slotIndex, alignedByteOffset;
  RenderInputElement(const char *name, uint32_t index, uint32_t location, RenderFormat format, uint32_t slot,
                     uint32_t offset)
      : semanticName(name), semanticIndex(index), location(location), format(format), slotIndex(slot),
        alignedByteOffset(offset) {}
};
}  // namespace plume
