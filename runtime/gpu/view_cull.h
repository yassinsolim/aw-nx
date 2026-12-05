#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

// MW2_VIEW_CULL=1: a draw whose every vertex lies beyond one plane of the view
// is not made (vulkan/renderer_viewcull.cpp asks; this is the arithmetic, with
// nothing of the renderer in it, so a PC can check it against the title's
// programs run another way: tools/xenos_vertex_eval.py, tests/view_cull_test.cpp).
//
// Such a draw rasterises nothing: every triangle of it is outside the clip
// volume, whatever its indices are. The title draws them all the same -- it
// culls an object by its box, and then draws every surface of an object it
// keeps -- and on the Switch a triangle costs its vertices whether it is seen
// or not.
//
// A vertex program's position is found without running the program for each
// vertex. Once a program (Analyse): its instructions are walked with every
// register component held as constant, affine in one fetched element (the
// position as the vertex buffer has it), or neither; sums keep the kind,
// products of an affine with a constant are affine, anything else of an
// affine is neither. A program whose position comes out affine in one element
// can be culled by; any other is refused and its draws are made as before --
// a program with a predicate, a loop, relative addressing, or a position that
// takes two elements (weights and bones) or anything not linear.
//
// Once a draw (MapFor): the program is run on the element's zero and its unit
// vectors with the draw's own constants, which gives the position's x, y and
// w as rows over the element. The same run on magnitudes (every term taken
// positive) bounds what a chip's 32-bit arithmetic can differ from that by,
// and a vertex counts as beyond a plane only when it is beyond it by more
// than that bound.
//
// Then the draw's vertices from its lowest to its highest (AllOutside): each
// element through the rows, until one is inside every plane.
namespace gpu::view_cull
{
    // Where a program's position comes from: one element of one vertex buffer.
    struct Element
    {
        uint32_t slot = 0;      // the fetch constant, 0 to 95
        uint32_t stride = 0;    // dwords a vertex
        uint32_t offset = 0;    // dwords into the vertex
        uint32_t format = 0;    // the fetch's format, with its two flags
        bool isSigned = false, isInteger = false;
        uint32_t count = 0;     // components the format holds, 1 to 4
        uint32_t dwords = 0;    // dwords it takes
    };

    struct Program;
    struct ProgramDeleter { void operator()(Program* program) const; };
    using ProgramPtr = std::unique_ptr<Program, ProgramDeleter>;

    // `words`: the microcode in host byte order. Never null.
    ProgramPtr Analyse(const uint32_t* words, size_t count);
    // Why its draws are left alone; "" when they can be culled.
    const char* Refused(const Program& program);
    inline bool Usable(const Program& program) { return !Refused(program)[0]; }
    const Element& ElementOf(const Program& program);

    // The position's x, y and w over the element's components and 1 (the
    // last entry of each), and the rounding bound likewise over their sizes.
    struct Map
    {
        float x[5], y[5], w[5], bound[5];
    };
    // `constants`: the vertex program's 256 float constants, four floats
    // each; `booleans`: the 256 boolean constants, eight words. False when
    // the rows are not numbers.
    bool MapFor(const Program& program, const float* constants, const uint32_t* booleans, Map& map);

    // The lowest and the highest vertex a draw's `count` indices name, as the
    // guest holds them (big-endian; `wide`: 32 bits each, else 16). False
    // when there are none or one is the restart index, which no pipeline here
    // honours: such a draw reads a vertex outside its window (WriteIndices).
    bool IndexWindow(const uint8_t* indices, uint32_t count, bool wide, uint32_t& lowest, uint32_t& highest);

    // Whether each of the `vertices` from `data` (the first one's element, as
    // the guest holds it; `endian` the fetch constant's) is beyond one and
    // the same plane: left, right, bottom, top, or behind. `scanned`: how
    // many were looked at.
    bool AllOutside(const Map& map, const Element& element, const uint8_t* data, uint32_t vertices,
                    uint32_t endian, uint32_t& scanned);
    // One vertex's x, y and w by the rows, and its bound: what AllOutside
    // compares, for a check against the program run another way.
    bool PositionOf(const Map& map, const Element& element, const uint8_t* vertex, uint32_t endian, float position[4]);
}
