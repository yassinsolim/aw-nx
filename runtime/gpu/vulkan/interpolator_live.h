#pragma once
#include "xenos_ucode.h"

#include <cstddef>
#include <cstdint>
#include <vector>

// Which components of the interpolators a pixel program can still see.
//
// The interpolators arrive in the low temporaries, and a program uses the same
// registers for its own work: a register it reads is not an input when every
// way to the read writes it first. A vertex shader made for the pixel shader
// it is drawn with (shader::form) need not write those, and on the Switch's
// chip a vertex pays for each one it writes.
//
// The answer errs one way. A component is left out only when no path from the
// program's start reads it before writing it: a write that may not happen (a
// predicate, a boolean constant, an address register's destination) does not
// count as one, and a read that might happen does.
namespace xenos
{
    // Bit register * 4 + component, for the sixteen interpolators.
    using ComponentSet = uint64_t;
    constexpr ComponentSet kEveryComponent = ~ComponentSet(0);

    inline ComponentSet ComponentsOf(uint32_t reg, uint32_t mask)
    {
        return reg < kInterpolatorCount ? ComponentSet(mask & 0xF) << (reg * 4) : 0;
    }

    // The registers of a set, a bit each.
    inline uint32_t RegistersOf(ComponentSet set)
    {
        uint32_t registers = 0;
        for (uint32_t reg = 0; reg < kInterpolatorCount; reg++)
            if ((set >> (reg * 4)) & 0xF) registers |= 1u << reg;
        return registers;
    }

    // What an ALU instruction reads through one register operand, of which it
    // uses the components in `used`.
    inline ComponentSet OperandReads(const Alu& op, uint32_t source, uint32_t used)
    {
        if (!op.SourceIsTemp(source)) return 0;
        const uint32_t reg = op.SourceRegister(source);
        if (reg & 0x40) return kEveryComponent;     // relative to aL
        uint32_t mask = 0;
        for (uint32_t c = 0; c < 4; c++)
            if (used & (1u << c)) mask |= 1u << op.SwizzledComponent(op.SourceSwizzle(source), c);
        return ComponentsOf(reg & 0x3F, mask);
    }

    inline ComponentSet VectorReads(const Alu& op)
    {
        // Operations that work a component at a time read what they write. The
        // rest read what they read, written anywhere or not: some of them kill
        // the pixel or set the predicate.
        uint32_t used = 0xF, third = 0xF;
        switch (op.Vector())
        {
        case VectorOpcode::Add: case VectorOpcode::Mul: case VectorOpcode::Max: case VectorOpcode::Min:
        case VectorOpcode::Seq: case VectorOpcode::Sgt: case VectorOpcode::Sge: case VectorOpcode::Sne:
        case VectorOpcode::Frc: case VectorOpcode::Trunc: case VectorOpcode::Floor:
        case VectorOpcode::Mad:
        case VectorOpcode::CndEq: case VectorOpcode::CndGe: case VectorOpcode::CndGt:
            used = third = op.VectorResultMask();
            break;
        case VectorOpcode::Dp4:    used = op.VectorResultMask() ? 0xF : 0; break;
        case VectorOpcode::Dp3:    used = op.VectorResultMask() ? 0x7 : 0; break;
        case VectorOpcode::Dp2Add:
            used = op.VectorResultMask() ? 0x3 : 0;
            third = op.VectorResultMask() ? 0x1 : 0;
            break;
        default: break;
        }
        const uint32_t operands = VectorOperandCount(op.Vector());
        ComponentSet reads = OperandReads(op, 1, used);
        if (operands >= 2) reads |= OperandReads(op, 2, used);
        if (operands >= 3) reads |= OperandReads(op, 3, third);
        return reads;
    }

    inline ComponentSet ScalarReads(const Alu& op)
    {
        switch (op.Scalar())
        {
        case ScalarOpcode::RetainPrev: case ScalarOpcode::SetpClr:
            return 0;
        case ScalarOpcode::Mulsc0: case ScalarOpcode::Mulsc1: case ScalarOpcode::Addsc0:
        case ScalarOpcode::Addsc1: case ScalarOpcode::Subsc0: case ScalarOpcode::Subsc1:
            // A constant, and one component of a temporary named elsewhere.
            return ComponentsOf(op.ScalarConstantFormTemp(),
                                1u << op.SwizzledComponent(op.SourceSwizzle(3), 0));
        // Two operands: the swizzle's fourth slot and its first, or its third
        // where the vector half has source 3 as its own.
        case ScalarOpcode::Adds: case ScalarOpcode::Muls: case ScalarOpcode::MulsPrev2:
        case ScalarOpcode::Maxs: case ScalarOpcode::Mins: case ScalarOpcode::Subs:
        case ScalarOpcode::MaxAs: case ScalarOpcode::MaxAsf:
            return OperandReads(op, 3, 0x8 | (VectorOperandCount(op.Vector()) == 3 ? 0x4 : 0x1));
        // One operand.
        case ScalarOpcode::AddsPrev: case ScalarOpcode::MulsPrev: case ScalarOpcode::SubsPrev:
        case ScalarOpcode::Seqs: case ScalarOpcode::Sgts: case ScalarOpcode::Sges: case ScalarOpcode::Snes:
        case ScalarOpcode::Frcs: case ScalarOpcode::Truncs: case ScalarOpcode::Floors:
        case ScalarOpcode::Exp: case ScalarOpcode::Logc: case ScalarOpcode::Log:
        case ScalarOpcode::Rcpc: case ScalarOpcode::Rcpf: case ScalarOpcode::Rcp:
        case ScalarOpcode::Rsqc: case ScalarOpcode::Rsqf: case ScalarOpcode::Rsq:
        case ScalarOpcode::Sqrt: case ScalarOpcode::Sin: case ScalarOpcode::Cos:
        case ScalarOpcode::SetpEq: case ScalarOpcode::SetpNe: case ScalarOpcode::SetpGt:
        case ScalarOpcode::SetpGe: case ScalarOpcode::SetpInv: case ScalarOpcode::SetpPop:
        case ScalarOpcode::SetpRstr:
        case ScalarOpcode::KillsEq: case ScalarOpcode::KillsGt: case ScalarOpcode::KillsGe:
        case ScalarOpcode::KillsNe: case ScalarOpcode::KillsOne:
            return OperandReads(op, 3, 0x8);
        default:
            return OperandReads(op, 3, 0xF);
        }
    }

    // What is still wanted before an instruction, given what is after it.
    // `certain` is false where the instruction's block may not run.
    inline ComponentSet LiveBefore(const Alu& op, ComponentSet after, bool certain)
    {
        if (certain && !op.IsPredicated() && !op.IsExport())
        {
            if (!op.VectorDestRelative()) after &= ~ComponentsOf(op.VectorDest(), op.VectorWriteMask());
            // A scalar half that keeps the previous result writes nothing
            // when there is none, so it is not counted on.
            if (!op.ScalarDestRelative() && op.Scalar() != ScalarOpcode::RetainPrev)
                after &= ~ComponentsOf(op.ScalarDest(), op.ScalarWriteMask());
        }
        return after | VectorReads(op) | ScalarReads(op);
    }

    inline ComponentSet LiveBefore(const Fetch& op, ComponentSet after, bool certain)
    {
        const uint32_t source = op.SourceRegister(), swizzle = op.TextureSourceSwizzle();
        uint32_t reads = 0xF, writes = 0;
        for (uint32_t c = 0; c < 4; c++)
            if (op.DestComponent(c) <= 5) writes |= 1u << c;    // 7 keeps the component
        switch (op.Opcode())
        {
        case FetchOpcode::TextureFetch:
        case FetchOpcode::GetWeights:
        {
            const uint32_t axes = op.Dimension() == FetchDimension::D1 ? 1
                                : op.Dimension() == FetchDimension::D2 ? 2 : 3;
            reads = 0;
            for (uint32_t i = 0; i < axes; i++) reads |= 1u << ((swizzle >> (2 * i)) & 3);
            break;
        }
        case FetchOpcode::GetGradients: reads = 0x3; break;
        case FetchOpcode::SetLod: reads = 1u << (swizzle & 3); writes = 0; break;
        case FetchOpcode::VertexFetch: break;
        case FetchOpcode::GetBorderColourFrac: reads = 0; break;
        default: writes = 0; break;
        }
        if (certain && !op.IsPredicated()) after &= ~ComponentsOf(op.DestRegister(), writes);
        return after | ComponentsOf(source, reads);
    }

    // What the program can see of its interpolators at its start; everything,
    // for a program with a subroutine or an instruction outside its words.
    inline ComponentSet LiveInterpolators(const std::vector<ControlFlow>& flow,
                                          const uint32_t* words, size_t count)
    {
        const size_t size = flow.size();
        std::vector<ComponentSet> before(size + 1, 0);      // the last is the program's end
        const auto at = [&](uint32_t target) { return target < size ? before[target] : 0; };
        // A set only grows from one pass to the next, so this ends; a program
        // without a backward jump is done in one, and one more to see it.
        for (bool changed = true; changed;)
        {
            changed = false;
            for (size_t i = size; i-- > 0;)
            {
                const ControlFlow& cf = flow[i];
                const ComponentSet next = before[i + 1];
                ComponentSet live = next;
                switch (cf.Opcode())
                {
                case ControlFlowOpcode::Nop:
                case ControlFlowOpcode::Alloc:
                case ControlFlowOpcode::MarkVsFetchDone:
                    break;
                case ControlFlowOpcode::LoopStart:
                case ControlFlowOpcode::LoopEnd:
                    live |= at(cf.Target());        // past the loop, or round it
                    break;
                case ControlFlowOpcode::CondJmp:
                    live = cf.IsUnconditional() ? at(cf.Target()) : next | at(cf.Target());
                    break;
                case ControlFlowOpcode::CondCall:
                case ControlFlowOpcode::Return:
                    return kEveryComponent;
                default:
                {
                    if (!cf.IsExec()) return kEveryComponent;
                    const bool certain = cf.Opcode() == ControlFlowOpcode::Exec ||
                                         cf.Opcode() == ControlFlowOpcode::ExecEnd;
                    for (uint32_t n = cf.Count(); n-- > 0;)
                    {
                        const size_t word = size_t(cf.Address() + n) * 3;
                        if (word + 3 > count) return kEveryComponent;
                        const uint32_t* w = words + word;
                        live = cf.IsFetch(n) ? LiveBefore(Fetch{ w[0], w[1], w[2] }, live, certain)
                                             : LiveBefore(Alu{ w[0], w[1], w[2] }, live, certain);
                    }
                    break;
                }
                }
                if (live != before[i]) { before[i] = live; changed = true; }
            }
        }
        return before[0];
    }
}
