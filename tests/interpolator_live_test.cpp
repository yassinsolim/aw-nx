// The interpolators a pixel program can still see
// (runtime/gpu/vulkan/interpolator_live.h), on programs put together here in
// the microcode's own encoding. A vertex shader drawn with the program leaves
// the others unwritten (MW2_LEAN_VS), so one left out by mistake is a picture
// made from nothing: every doubt has to count as a read.
#include "../runtime/gpu/vulkan/interpolator_live.h"

#include <cstdio>
#include <initializer_list>
#include <vector>

using namespace xenos;

namespace
{
    int g_failed = 0, g_checks = 0;

    struct Instruction
    {
        uint32_t w[3]{};
        bool fetch = false;
    };

    constexpr uint32_t kWhole = 0xF, kIdentity = 0x00, kConstant = 256;
    constexpr uint32_t kXyzw = 03210;               // a fetch's destination: x y z w as they come
    // Every component of an operand taken from the one: fields are relative
    // to where they stand.
    constexpr uint32_t Splat(uint32_t c)
    {
        uint32_t swizzle = 0;
        for (uint32_t i = 0; i < 4; i++) swizzle |= ((c - i) & 3) << (2 * i);
        return swizzle;
    }

    // `to`.mask = op(a, b), either a register, kConstant, or 64 + a register
    // for one relative to aL.
    Instruction Vector(VectorOpcode op, uint32_t to, uint32_t mask, uint32_t a, uint32_t b,
                       uint32_t swizzleA = kIdentity, uint32_t swizzleB = kIdentity)
    {
        const auto temp = [](uint32_t r) { return r < kConstant ? 1u : 0u; };
        return { { to | (mask << 16) | (uint32_t(ScalarOpcode::RetainPrev) << 26),
                   (swizzleB << 8) | (swizzleA << 16),
                   ((b & 0xFF) << 8) | ((a & 0xFF) << 16) | (uint32_t(op) << 24) |
                       (temp(b) << 30) | (temp(a) << 31) } };
    }
    Instruction Move(uint32_t to, uint32_t mask, uint32_t from, uint32_t swizzle = kIdentity)
    {
        return Vector(VectorOpcode::Max, to, mask, from, from, swizzle, swizzle);
    }
    Instruction Colour(uint32_t from)
    {
        Instruction i = Move(0, kWhole, from);
        i.w[0] |= 1u << 15;
        return i;
    }
    Instruction Predicated(Instruction i)
    {
        i.w[1] |= i.fetch ? 1u << 31 : 1u << 28;
        return i;
    }
    Instruction Relative(Instruction i) { i.w[0] |= 1u << 6; return i; }
    // `to`.mask = op(source 3), the vector half writing nothing.
    Instruction Scalar(ScalarOpcode op, uint32_t to, uint32_t mask, uint32_t from, uint32_t swizzle = kIdentity)
    {
        return { { (to << 8) | (mask << 20) | (uint32_t(op) << 26), swizzle,
                   from | (uint32_t(VectorOpcode::Max) << 24) | (1u << 29) } };
    }
    Instruction Texture(uint32_t to, uint32_t from, FetchDimension dimension, uint32_t components = kXyzw,
                        uint32_t coordinates = 0 | (1 << 2) | (2 << 4))
    {
        return { { uint32_t(FetchOpcode::TextureFetch) | (from << 5) | (to << 12) | (coordinates << 26),
                   components, uint32_t(dimension) << 14 }, true };
    }

    struct Block
    {
        ControlFlowOpcode op = ControlFlowOpcode::Exec;
        std::vector<Instruction> body;
        uint32_t target = 0;            // of a jump or a loop
        bool always = false;            // a jump that is not conditional
    };

    ComponentSet Live(const std::vector<Block>& blocks)
    {
        std::vector<ControlFlow> flow;
        std::vector<uint32_t> words;
        for (const Block& block : blocks)
        {
            uint32_t sequence = 0;
            for (size_t n = 0; n < block.body.size(); n++) sequence |= block.body[n].fetch ? 1u << (2 * n) : 0;
            const uint32_t first = uint32_t(words.size() / 3);
            for (const Instruction& i : block.body) words.insert(words.end(), i.w, i.w + 3);
            ControlFlow cf;
            cf.word1 = uint32_t(block.op) << 12;
            cf.word0 = cf.IsExec() ? first | (uint32_t(block.body.size()) << 12) | (sequence << 16)
                                   : block.target | (block.always ? 1u << 13 : 0);
            flow.push_back(cf);
        }
        return LiveInterpolators(flow, words.data(), words.size());
    }

    ComponentSet Set(std::initializer_list<ComponentSet> parts)
    {
        ComponentSet all = 0;
        for (const ComponentSet part : parts) all |= part;
        return all;
    }

    void Check(const char* name, const std::vector<Block>& blocks, ComponentSet expected)
    {
        g_checks++;
        const ComponentSet live = Live(blocks);
        if (live == expected) return;
        g_failed++;
        std::printf("FAILED %s: %016llX, expected %016llX\n", name, (unsigned long long)live,
                    (unsigned long long)expected);
    }
}

int main()
{
    using Op = ControlFlowOpcode;
    const auto R = [](uint32_t reg, uint32_t mask = kWhole) { return ComponentsOf(reg, mask); };

    Check("read", { { Op::ExecEnd, { Colour(3) } } }, R(3));
    Check("written, then read", { { Op::ExecEnd, { Move(3, kWhole, kConstant), Colour(3) } } }, 0);
    Check("read by the instruction that writes it", { { Op::ExecEnd, { Move(3, kWhole, 3), Colour(3) } } }, R(3));
    Check("written in part", { { Op::ExecEnd, { Move(3, 0x7, kConstant), Colour(3) } } }, R(3, 0x8));
    Check("written in two parts",
          { { Op::Exec, { Move(3, 0x3, kConstant) } }, { Op::ExecEnd, { Move(3, 0xC, kConstant), Colour(3) } } }, 0);
    Check("above the sixteenth", { { Op::ExecEnd, { Colour(20) } } }, 0);

    // A write that may not happen, and one whose place is not known.
    Check("predicated write", { { Op::ExecEnd, { Predicated(Move(3, kWhole, kConstant)), Colour(3) } } }, R(3));
    Check("relative write", { { Op::ExecEnd, { Relative(Move(3, kWhole, kConstant)), Colour(3) } } }, R(3));
    for (const Op op : { Op::CondExec, Op::CondExecPred, Op::CondExecPredClean })
        Check("write in a block that may not run",
              { { op, { Move(3, kWhole, kConstant) } }, { Op::ExecEnd, { Colour(3) } } }, R(3));
    Check("read in a block that may not run", { { Op::CondExecPred, { Move(20, kWhole, 3) } },
                                                { Op::ExecEnd, { Colour(20) } } }, R(3));
    Check("predicated read", { { Op::ExecEnd, { Predicated(Move(20, kWhole, 3)) } } }, R(3));
    Check("relative read", { { Op::ExecEnd, { Move(20, kWhole, 64 + 3) } } }, kEveryComponent);
    Check("a scalar half that keeps the last result is no write",
          { { Op::ExecEnd, { Scalar(ScalarOpcode::RetainPrev, 3, kWhole, 5), Colour(3) } } }, R(3));

    // Which components an operation reads.
    Check("one component of a write", { { Op::ExecEnd, { Move(20, 0x1, 3) } } }, R(3, 0x1));
    Check("swizzled", { { Op::ExecEnd, { Move(20, 0x3, 3, Splat(2)) } } }, R(3, 0x4));
    Check("dp3", { { Op::ExecEnd, { Vector(VectorOpcode::Dp3, 20, 0x1, 3, 4) } } }, Set({ R(3, 0x7), R(4, 0x7) }));
    Check("dp4", { { Op::ExecEnd, { Vector(VectorOpcode::Dp4, 20, 0x8, 3, kConstant) } } }, R(3));
    Check("a kill that writes nothing", { { Op::ExecEnd, { Vector(VectorOpcode::KillGt, 20, 0, 3, kConstant) } } }, R(3));
    Check("one scalar operand", { { Op::ExecEnd, { Scalar(ScalarOpcode::Rcp, 20, 0x1, 3) } } }, R(3, 0x8));
    Check("two scalar operands", { { Op::ExecEnd, { Scalar(ScalarOpcode::Muls, 20, 0x1, 3) } } }, R(3, 0x9));
    Check("a scalar kill", { { Op::ExecEnd, { Scalar(ScalarOpcode::KillsGt, 0, 0, 3) } } }, R(3, 0x8));
    // mulsc: the temporary's number is bit 0 of the opcode, the source-is-
    // temporary bit and the swizzle's middle: 2 | 4, component x.
    Check("a scalar with a constant",
          { { Op::ExecEnd, { Scalar(ScalarOpcode::Mulsc0, 20, 0x1, 200, 1u << 2) } } }, R(6, 0x1));

    // Fetches.
    Check("texture, two axes", { { Op::ExecEnd, { Texture(20, 3, FetchDimension::D2) } } }, R(3, 0x3));
    Check("texture, one axis from w",
          { { Op::ExecEnd, { Texture(20, 3, FetchDimension::D1, kXyzw, 3) } } }, R(3, 0x8));
    Check("texture, three axes", { { Op::ExecEnd, { Texture(20, 3, FetchDimension::D3) } } }, R(3, 0x7));
    Check("cube", { { Op::ExecEnd, { Texture(20, 3, FetchDimension::Cube) } } }, R(3, 0x7));
    Check("into its own coordinates", { { Op::ExecEnd, { Texture(3, 3, FetchDimension::D2), Colour(3) } } }, R(3, 0x3));
    Check("fetched over", { { Op::ExecEnd, { Texture(4, 3, FetchDimension::D2), Colour(4) } } }, R(3, 0x3));
    Check("a fetch that keeps y", { { Op::ExecEnd, { Texture(4, 3, FetchDimension::D2, 0 | (7 << 3) | (2 << 6) | (3 << 9)),
                                                     Colour(4) } } }, Set({ R(3, 0x3), R(4, 0x2) }));
    Check("predicated fetch", { { Op::ExecEnd, { Predicated(Texture(4, 3, FetchDimension::D2)), Colour(4) } } },
          Set({ R(3, 0x3), R(4) }));

    // Ways round. A jump: 0 jump to 2, 1 writes r3, 2 reads it.
    const Block writes{ Op::Exec, { Move(3, kWhole, kConstant) } }, reads{ Op::ExecEnd, { Colour(3) } };
    Check("a jump past the write", { { Op::CondJmp, {}, 2 }, writes, reads }, R(3));
    Check("a write before the jump", { writes, { Op::CondJmp, {}, 3 }, { Op::Exec, { Move(20, kWhole, 3) } }, reads }, 0);
    Check("a jump always taken past a read",
          { { Op::CondJmp, {}, 2, true }, { Op::Exec, { Move(20, kWhole, 5) } }, reads }, R(3));
    // A loop whose body reads what its last turn wrote: the first has only
    // the interpolator. And one that may run no turn at all.
    Check("a loop", { { Op::LoopStart, {}, 4 }, { Op::Exec, { Move(20, kWhole, 5) } },
                      { Op::Exec, { Move(5, kWhole, kConstant) } }, { Op::LoopEnd, {}, 1 }, { Op::ExecEnd, { Colour(20) } } },
          R(5));
    Check("a write in a loop", { { Op::LoopStart, {}, 3 }, writes, { Op::LoopEnd, {}, 1 }, reads }, R(3));
    // The read is reached only by going round: 1 falls to 2, which jumps back.
    Check("a jump back", { { Op::CondJmp, {}, 2 }, { Op::Exec, { Move(20, kWhole, 7) } }, { Op::CondJmp, {}, 1 },
                           { Op::ExecEnd, { Colour(20) } } }, R(7));
    Check("a subroutine", { { Op::CondCall, {}, 1 }, { Op::ExecEnd, { Move(3, kWhole, kConstant) } } }, kEveryComponent);

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
