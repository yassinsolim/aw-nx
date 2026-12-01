// aw-nx tools/test_vertex_convert.cpp: the latched keys render/vertex_format.cpp reads, as globals the test sets.
#pragma once
namespace banjo::renut_gpu {
inline bool g_test_neon_swap = true, g_test_vertex_finite = true, g_test_fused = false, g_test_packed = false;
inline bool NeonSwapOn() { return g_test_neon_swap; }
inline bool VertexFiniteOn() { return g_test_vertex_finite; }
inline bool AwFusedConvertOn() { return g_test_fused; }
inline bool AwPackedNormalsOn() { return g_test_packed; }
}  // namespace banjo::renut_gpu
