// MW2_VIEW_CULL's arithmetic (view_cull.h): which element a vertex program's
// position is affine in, the position's rows for a draw, and whether a run of
// vertices lies beyond one plane. One walk of a program's instructions serves
// both readings of it -- what kind each register component is, and its value
// at the element's zero and unit vectors -- so the two cannot come to differ
// in what an instruction reads or writes. The operations are the
// translator's (vulkan/shader_translator.cpp), one for one.
#include "view_cull.h"
#include "vulkan/xenos_ucode.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <vector>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

using namespace xenos;

namespace gpu::view_cull
{
    struct Program
    {
        const char* refused = "";
        Element element;
        // An exec block: `count` instructions from `first`; a conditional one
        // runs when boolean constant `boolean` is `wanted`. `needed`: the
        // position hears of it (Slice).
        struct Block
        {
            bool conditional = false, wanted = false, needed = false;
            uint32_t boolean = 0, first = 0, count = 0;
        };
        struct Step { uint32_t w0 = 0, w1 = 0, w2 = 0; bool fetch = false, needed = false; };
        std::vector<Block> blocks;
        std::vector<Step> steps;
        // A temporary's place among the ones the program names.
        uint8_t dense[64];
        uint32_t temps = 0;
        // What a chip's arithmetic may differ by, as a share of the
        // magnitudes summed: a rounding an operation, eight operations an
        // instruction the position hears of, twice over. Never for fewer
        // than sixteen instructions: two slices that do the same sums, one
        // of them with a move more, then have the same bound, and so the
        // same rows to the byte.
        double bound = 0.0;
        // The position's slice: a number for its instructions and the
        // element, the constants they read in ascending order, and the
        // booleans its blocks ask.
        uint64_t slice = 0;
        std::vector<uint8_t> constantsRead;
        uint32_t booleansRead[8]{};
    };

    void ProgramDeleter::operator()(Program* program) const { delete program; }
    const char* Refused(const Program& program) { return program.refused; }
    const Element& ElementOf(const Program& program) { return program.element; }

    namespace
    {
        // A vertex format: components, dwords, and for each component its
        // width, its shift and which dword (the translator's table). kind: 0
        // packed integers, 1 floats, 2 half floats.
        struct Layout
        {
            uint8_t count, dwords;
            uint8_t width[4], shift[4], word[4];
            uint8_t kind;
        };
        bool LayoutOf(uint32_t format, Layout& layout)
        {
            switch (format)
            {
            case 6:  layout = { 4, 1, { 8, 8, 8, 8 },     { 0, 8, 16, 24 },  { 0, 0, 0, 0 }, 0 }; return true;
            case 7:  layout = { 4, 1, { 10, 10, 10, 2 },  { 0, 10, 20, 30 }, { 0, 0, 0, 0 }, 0 }; return true;
            case 16: layout = { 3, 1, { 11, 11, 10, 0 },  { 0, 11, 22, 0 },  { 0, 0, 0, 0 }, 0 }; return true;
            case 17: layout = { 3, 1, { 10, 11, 11, 0 },  { 0, 10, 21, 0 },  { 0, 0, 0, 0 }, 0 }; return true;
            case 25: layout = { 2, 1, { 16, 16, 0, 0 },   { 0, 16, 0, 0 },   { 0, 0, 0, 0 }, 0 }; return true;
            case 26: layout = { 4, 2, { 16, 16, 16, 16 }, { 0, 16, 0, 16 },  { 0, 0, 1, 1 }, 0 }; return true;
            case 33: layout = { 1, 1, { 32, 0, 0, 0 },    { 0, 0, 0, 0 },    { 0, 0, 0, 0 }, 0 }; return true;
            case 34: layout = { 2, 2, { 32, 32, 0, 0 },   { 0, 0, 0, 0 },    { 0, 1, 0, 0 }, 0 }; return true;
            case 35: layout = { 4, 4, { 32, 32, 32, 32 }, { 0, 0, 0, 0 },    { 0, 1, 2, 3 }, 0 }; return true;
            case 31: layout = { 2, 1, { 16, 16, 0, 0 },   { 0, 16, 0, 0 },   { 0, 0, 0, 0 }, 2 }; return true;
            case 32: layout = { 4, 2, { 16, 16, 16, 16 }, { 0, 16, 0, 16 },  { 0, 0, 1, 1 }, 2 }; return true;
            case 36: layout = { 1, 1, { 32, 0, 0, 0 },    { 0, 0, 0, 0 },    { 0, 0, 0, 0 }, 1 }; return true;
            case 37: layout = { 2, 2, { 32, 32, 0, 0 },   { 0, 0, 0, 0 },    { 0, 1, 0, 0 }, 1 }; return true;
            case 38: layout = { 4, 4, { 32, 32, 32, 32 }, { 0, 0, 0, 0 },    { 0, 1, 2, 3 }, 1 }; return true;
            case 57: layout = { 3, 3, { 32, 32, 32, 0 },  { 0, 0, 0, 0 },    { 0, 1, 2, 0 }, 1 }; return true;
            default: return false;
            }
        }

        bool Is(const Element& element, uint32_t slot, uint32_t stride, const Fetch& fetch)
        {
            return element.slot == slot && element.stride == stride && fetch.Offset() >= 0 &&
                   element.offset == uint32_t(fetch.Offset()) && element.format == fetch.VertexFormat() &&
                   element.isSigned == fetch.SignedComponents() && element.isInteger == fetch.IntegerComponents();
        }

        // What an instruction does besides adding and multiplying.
        enum class Fn
        {
            Max, Min, Seq, Sgt, Sge, Sne, Frc, Trunc, Floor, CndEq, CndGe, CndGt, MulsPrev2, Exp, Log, Rcp, Rsq,
            Sqrt, Sin, Cos, SeqZero, SgtZero, SgeZero, SneZero, Clamp,
        };

        // ---- the first reading: what kind a component is ----
        enum Class : uint8_t { kConstant, kAffine, kOther };
        struct Classes
        {
            using T = Class;
            Class temps[64][4];
            bool named[64]{};
            Classes()
            {
                for (auto& temp : temps)
                    for (Class& c : temp) c = kConstant;
                temps[0][0] = kOther;        // the title's index
            }
            T* temp(uint32_t reg) { named[reg & 63] = true; return temps[reg & 63]; }
            T constant(uint32_t, uint32_t) { return kConstant; }
            T literal(double) { return kConstant; }
            T element(uint32_t, int32_t) { return kAffine; }
            T unknown() { return kOther; }
            T negate(T a) { return a; }
            T absolute(T a) { return a == kAffine ? kOther : a; }
            T add(T a, T b) { return std::max(a, b); }
            T sub(T a, T b) { return std::max(a, b); }
            T mul(T a, T b)
            {
                return (a == kOther || b == kOther || (a == kAffine && b == kAffine)) ? kOther : std::max(a, b);
            }
            T apply(Fn, T a, T b, T c) { return std::max({ a, b, c }) == kConstant ? kConstant : kOther; }
            // One of two by a condition: the title's way of putting a 1
            // beside three fetched components is a select by a constant.
            T select(Fn, T a, T b, T c) { return a == kConstant ? std::max(b, c) : kOther; }
            T either(T a, T b) { return std::max(a, b); }
        };

        // ---- the second: its value at the element's zero and unit vectors,
        // and the same with every term taken positive ----
        constexpr uint32_t kProbes = 5;
        struct Probe { double v[kProbes], m[kProbes]; };
        struct Values
        {
            using T = Probe;
            const Program& program;
            const float* constants;
            Probe temps[64][4];
            Values(const Program& program, const float* constants) : program(program), constants(constants)
            {
                std::memset(static_cast<void*>(temps), 0, sizeof(Probe) * 4 * program.temps);
            }
            T* temp(uint32_t reg) { return temps[program.dense[reg & 63]]; }
            T literal(double x)
            {
                T out;
                for (uint32_t q = 0; q < kProbes; q++) { out.v[q] = x; out.m[q] = std::fabs(x); }
                return out;
            }
            T constant(uint32_t reg, uint32_t component) { return literal(double(constants[(reg & 255) * 4 + component])); }
            T element(uint32_t component, int32_t adjust)
            {
                T out = literal(0.0);
                out.v[component + 1] = out.m[component + 1] = std::ldexp(1.0, adjust);
                return out;
            }
            T unknown() { return literal(0.0); }
            T negate(T a) { for (double& v : a.v) v = -v; return a; }
            T absolute(T a) { for (double& v : a.v) v = std::fabs(v); return a; }
            T add(const T& a, const T& b)
            {
                T out;
                for (uint32_t q = 0; q < kProbes; q++) { out.v[q] = a.v[q] + b.v[q]; out.m[q] = a.m[q] + b.m[q]; }
                return out;
            }
            T sub(const T& a, const T& b)
            {
                T out;
                for (uint32_t q = 0; q < kProbes; q++) { out.v[q] = a.v[q] - b.v[q]; out.m[q] = a.m[q] + b.m[q]; }
                return out;
            }
            T mul(const T& a, const T& b)
            {
                T out;
                for (uint32_t q = 0; q < kProbes; q++) { out.v[q] = a.v[q] * b.v[q]; out.m[q] = a.m[q] * b.m[q]; }
                return out;
            }
            // Only ever of constants where the position hears of it (the
            // first reading saw to that), so the size of the answer is the
            // answer's own.
            T apply(Fn fn, const T& a, const T& b, const T& c)
            {
                constexpr double kMost = 3.402823466e+38;
                T out;
                for (uint32_t q = 0; q < kProbes; q++)
                {
                    const double x = a.v[q], y = b.v[q], z = c.v[q];
                    double v = 0.0, m = -1.0;
                    switch (fn)
                    {
                    case Fn::Max: v = std::max(x, y); m = std::max(a.m[q], b.m[q]); break;
                    case Fn::Min: v = std::min(x, y); m = std::max(a.m[q], b.m[q]); break;
                    case Fn::Seq: v = x == y ? 1.0 : 0.0; break;
                    case Fn::Sgt: v = x > y ? 1.0 : 0.0; break;
                    case Fn::Sge: v = x >= y ? 1.0 : 0.0; break;
                    case Fn::Sne: v = x != y ? 1.0 : 0.0; break;
                    case Fn::Frc: v = x - std::floor(x); m = 1.0; break;
                    case Fn::Trunc: v = std::trunc(x); m = a.m[q]; break;
                    case Fn::Floor: v = std::floor(x); m = a.m[q] + 1.0; break;
                    case Fn::CndEq: case Fn::CndGe: case Fn::CndGt: break;      // select's
                    case Fn::MulsPrev2: v = (z == -kMost || !(y >= 0.0)) ? -kMost : x * z; break;
                    case Fn::Exp: v = std::exp2(x); break;
                    case Fn::Log: v = std::log2(x); break;
                    case Fn::Rcp: v = 1.0 / x; break;
                    case Fn::Rsq: v = 1.0 / std::sqrt(x); break;
                    case Fn::Sqrt: v = std::sqrt(x); break;
                    case Fn::Sin: v = std::sin(x); break;
                    case Fn::Cos: v = std::cos(x); break;
                    case Fn::SeqZero: v = x == 0.0 ? 1.0 : 0.0; break;
                    case Fn::SgtZero: v = x > 0.0 ? 1.0 : 0.0; break;
                    case Fn::SgeZero: v = x >= 0.0 ? 1.0 : 0.0; break;
                    case Fn::SneZero: v = x != 0.0 ? 1.0 : 0.0; break;
                    case Fn::Clamp: v = std::min(std::max(x, 0.0), 1.0); m = std::min(a.m[q], 1.0); break;
                    }
                    out.v[q] = v;
                    out.m[q] = m < 0.0 ? std::fabs(v) : m;
                }
                return out;
            }
            T select(Fn fn, const T& a, const T& b, const T& c)
            {
                T out;
                for (uint32_t q = 0; q < kProbes; q++)
                {
                    const double x = a.v[q];
                    const bool first = fn == Fn::CndEq ? x == 0.0 : fn == Fn::CndGe ? x >= 0.0 : x > 0.0;
                    out.v[q] = first ? b.v[q] : c.v[q];
                    out.m[q] = first ? b.m[q] : c.m[q];
                }
                return out;
            }
            T either(const T&, const T& b) { return b; }
        };

        struct Source
        {
            bool temp = false, absolute = false, negate = false, relative = false;
            uint32_t reg = 0, swizzle = 0;
        };
        Source SourceOf(const Alu& op, uint32_t i)
        {
            Source s;
            const uint32_t reg = op.SourceRegister(i);
            s.temp = op.SourceIsTemp(i);
            s.swizzle = op.SourceSwizzle(i);
            s.negate = op.SourceNegate(i);
            if (s.temp)
            {
                s.reg = reg & 0x3F;
                s.absolute = (reg & 0x80) != 0;
                s.relative = (reg & 0x40) != 0;
            }
            else
            {
                s.reg = reg;
                s.absolute = op.AbsoluteConstants();
                s.relative = op.SourceConstantIsAddressed(i);
            }
            return s;
        }

        template<class D>
        const char* Load(const Alu& op, uint32_t i, D& d, typename D::T out[4])
        {
            const Source s = SourceOf(op, i);
            if (s.relative) return "relative addressing";
            for (uint32_t c = 0; c < 4; c++)
            {
                const uint32_t from = op.SwizzledComponent(s.swizzle, c);
                typename D::T value = s.temp ? d.temp(s.reg)[from] : d.constant(s.reg, from);
                if (s.absolute) value = d.absolute(value);
                if (s.negate) value = d.negate(value);
                out[c] = value;
            }
            return nullptr;
        }

        // The program, an instruction at a time. `booleans` null: every
        // conditional block, as one that may or may not run. `sliced`: only
        // the instructions the position hears of (Program::Step::needed),
        // which gives the position what all of them give it. Returns why the
        // program cannot be followed, or null with the position's components.
        template<class D>
        const char* Walk(const Program& p, const Element* element, const uint32_t* booleans, D& d,
                         typename D::T position[4], bool sliced = false)
        {
            using T = typename D::T;
            T previous = d.literal(0.0);
            bool havePrevious = false;
            for (uint32_t c = 0; c < 4; c++) position[c] = d.literal(0.0);
            uint32_t slot = 0, stride = 0;
            bool haveAddress = false;
            for (const Program::Block& block : p.blocks)
            {
                if (sliced && !block.needed) continue;
                bool maybe = false;
                if (block.conditional)
                {
                    if (!booleans) maybe = true;
                    else if ((((booleans[block.boolean / 32] >> (block.boolean % 32)) & 1) != 0) != block.wanted)
                        continue;
                }
                const auto put = [&](T& to, const T& value, bool unsure) {
                    to = (maybe || unsure) ? d.either(to, value) : value;
                };
                for (uint32_t n = 0; n < block.count; n++)
                {
                    const Program::Step& step = p.steps[block.first + n];
                    const bool skipped = sliced && !step.needed;
                    if (step.fetch)
                    {
                        const Fetch f{ step.w0, step.w1, step.w2 };
                        if (f.Opcode() != FetchOpcode::VertexFetch)
                        {
                            if (skipped) continue;
                            T* const to = d.temp(f.DestRegister());
                            for (uint32_t c = 0; c < 4; c++) put(to[c], d.unknown(), false);
                            continue;
                        }
                        if (!f.MustBeOne()) return "a vertex fetch that is not one";
                        if (f.IsPredicated()) return "a predicate";
                        // The address is the last whole fetch's, needed or not.
                        if (!f.IsMiniFetch())
                        {
                            slot = f.VertexFetchSlot();
                            stride = f.Stride();
                            haveAddress = true;
                        }
                        if (!haveAddress) return "a fetch with no address";
                        if (skipped) continue;
                        T* const to = d.temp(f.DestRegister());
                        Layout layout{};
                        const bool known = LayoutOf(f.VertexFormat(), layout);
                        const bool is = element && known && Is(*element, slot, stride, f);
                        for (uint32_t c = 0; c < 4; c++)
                        {
                            const uint32_t select = f.DestComponent(c);
                            if (select < 4)
                                put(to[c], !known ? d.unknown() : select >= layout.count ? d.literal(0.0)
                                           : is ? d.element(select, f.ExponentAdjust()) : d.unknown(), false);
                            else if (select == 4) put(to[c], d.literal(0.0), false);
                            else if (select == 5) put(to[c], d.literal(1.0), false);
                        }
                        continue;
                    }

                    if (skipped) continue;
                    const Alu op{ step.w0, step.w1, step.w2 };
                    if (op.IsPredicated()) return "a predicate";
                    T vector[4];
                    bool haveVector = false;
                    const uint32_t vectorMask = op.VectorResultMask();
                    if (vectorMask)
                    {
                        const VectorOpcode code = op.Vector();
                        const uint32_t operands = VectorOperandCount(code);
                        T a[4], b[4], c[4];
                        if (const char* why = Load(op, 1, d, a)) return why;
                        if (operands >= 2)
                            if (const char* why = Load(op, 2, d, b)) return why;
                        if (operands >= 3)
                            if (const char* why = Load(op, 3, d, c)) return why;
                        const auto each = [&](Fn fn, bool two, bool three) {
                            for (uint32_t i = 0; i < 4; i++)
                                vector[i] = d.apply(fn, a[i], two ? b[i] : a[i], three ? c[i] : a[i]);
                        };
                        const auto dot = [&](uint32_t terms) {
                            T sum = d.mul(a[0], b[0]);
                            for (uint32_t i = 1; i < terms; i++) sum = d.add(d.mul(a[i], b[i]), sum);
                            for (T& out : vector) out = sum;
                        };
                        switch (code)
                        {
                        case VectorOpcode::Add: for (uint32_t i = 0; i < 4; i++) vector[i] = d.add(a[i], b[i]); break;
                        case VectorOpcode::Mul: for (uint32_t i = 0; i < 4; i++) vector[i] = d.mul(a[i], b[i]); break;
                        case VectorOpcode::Mad:
                            for (uint32_t i = 0; i < 4; i++) vector[i] = d.add(d.mul(a[i], b[i]), c[i]);
                            break;
                        case VectorOpcode::Dp4: dot(4); break;
                        case VectorOpcode::Dp3: dot(3); break;
                        case VectorOpcode::Dp2Add:
                        {
                            const T sum = d.add(d.add(d.mul(a[0], b[0]), d.mul(a[1], b[1])), c[0]);
                            for (T& out : vector) out = sum;
                            break;
                        }
                        case VectorOpcode::Max: each(Fn::Max, true, false); break;
                        case VectorOpcode::Min: each(Fn::Min, true, false); break;
                        case VectorOpcode::Seq: each(Fn::Seq, true, false); break;
                        case VectorOpcode::Sgt: each(Fn::Sgt, true, false); break;
                        case VectorOpcode::Sge: each(Fn::Sge, true, false); break;
                        case VectorOpcode::Sne: each(Fn::Sne, true, false); break;
                        case VectorOpcode::Frc: each(Fn::Frc, false, false); break;
                        case VectorOpcode::Trunc: each(Fn::Trunc, false, false); break;
                        case VectorOpcode::Floor: each(Fn::Floor, false, false); break;
                        case VectorOpcode::CndEq:
                            for (uint32_t i = 0; i < 4; i++) vector[i] = d.select(Fn::CndEq, a[i], b[i], c[i]);
                            break;
                        case VectorOpcode::CndGe:
                            for (uint32_t i = 0; i < 4; i++) vector[i] = d.select(Fn::CndGe, a[i], b[i], c[i]);
                            break;
                        case VectorOpcode::CndGt:
                            for (uint32_t i = 0; i < 4; i++) vector[i] = d.select(Fn::CndGt, a[i], b[i], c[i]);
                            break;
                        case VectorOpcode::Max4:
                        {
                            T most = a[0];
                            for (uint32_t i = 1; i < 4; i++) most = d.apply(Fn::Max, most, a[i], most);
                            for (T& out : vector) out = most;
                            break;
                        }
                        default: return "an operation the cull does not follow";
                        }
                        haveVector = true;
                        if (op.VectorClamp())
                            for (T& out : vector) out = d.apply(Fn::Clamp, out, out, out);
                    }

                    T scalar = d.literal(0.0);
                    bool haveScalar = false;
                    const ScalarOpcode code = op.Scalar();
                    const bool retained = code == ScalarOpcode::RetainPrev;
                    if (retained)
                    {
                        if (op.ScalarWriteMask() && havePrevious)
                        {
                            scalar = previous;
                            haveScalar = true;
                        }
                    }
                    else
                    {
                        T x, y;
                        if (code >= ScalarOpcode::Mulsc0 && code <= ScalarOpcode::Subsc1)
                        {
                            if (op.SourceConstantIsAddressed(3)) return "relative addressing";
                            const uint32_t swizzle = op.SourceSwizzle(3);
                            x = d.constant(op.SourceRegister(3), op.SwizzledComponent(swizzle, 3));
                            y = d.temp(op.ScalarConstantFormTemp())[op.SwizzledComponent(swizzle, 0)];
                            if (op.AbsoluteConstants()) { x = d.absolute(x); y = d.absolute(y); }
                            if (op.SourceNegate(3)) { x = d.negate(x); y = d.negate(y); }
                        }
                        else
                        {
                            T source[4];
                            if (const char* why = Load(op, 3, d, source)) return why;
                            x = source[3];
                            y = source[VectorOperandCount(op.Vector()) == 3 ? 2 : 0];
                        }
                        switch (code)
                        {
                        case ScalarOpcode::Adds: case ScalarOpcode::Addsc0: case ScalarOpcode::Addsc1:
                            scalar = d.add(x, y); break;
                        case ScalarOpcode::Subs: case ScalarOpcode::Subsc0: case ScalarOpcode::Subsc1:
                            scalar = d.sub(x, y); break;
                        case ScalarOpcode::Muls: case ScalarOpcode::Mulsc0: case ScalarOpcode::Mulsc1:
                            scalar = d.mul(x, y); break;
                        case ScalarOpcode::AddsPrev: scalar = d.add(x, previous); break;
                        case ScalarOpcode::SubsPrev: scalar = d.sub(x, previous); break;
                        case ScalarOpcode::MulsPrev: scalar = d.mul(x, previous); break;
                        case ScalarOpcode::MulsPrev2: scalar = d.apply(Fn::MulsPrev2, x, y, previous); break;
                        case ScalarOpcode::Maxs: case ScalarOpcode::MaxAs: case ScalarOpcode::MaxAsf:
                            scalar = d.apply(Fn::Max, x, y, x); break;
                        case ScalarOpcode::Mins: scalar = d.apply(Fn::Min, x, y, x); break;
                        case ScalarOpcode::Seqs: scalar = d.apply(Fn::SeqZero, x, x, x); break;
                        case ScalarOpcode::Sgts: scalar = d.apply(Fn::SgtZero, x, x, x); break;
                        case ScalarOpcode::Sges: scalar = d.apply(Fn::SgeZero, x, x, x); break;
                        case ScalarOpcode::Snes: scalar = d.apply(Fn::SneZero, x, x, x); break;
                        case ScalarOpcode::Frcs: scalar = d.apply(Fn::Frc, x, x, x); break;
                        case ScalarOpcode::Truncs: scalar = d.apply(Fn::Trunc, x, x, x); break;
                        case ScalarOpcode::Floors: scalar = d.apply(Fn::Floor, x, x, x); break;
                        case ScalarOpcode::Exp: scalar = d.apply(Fn::Exp, x, x, x); break;
                        case ScalarOpcode::Logc: case ScalarOpcode::Log: scalar = d.apply(Fn::Log, x, x, x); break;
                        case ScalarOpcode::Rcpc: case ScalarOpcode::Rcpf: case ScalarOpcode::Rcp:
                            scalar = d.apply(Fn::Rcp, x, x, x); break;
                        case ScalarOpcode::Rsqc: case ScalarOpcode::Rsqf: case ScalarOpcode::Rsq:
                            scalar = d.apply(Fn::Rsq, x, x, x); break;
                        case ScalarOpcode::Sqrt: scalar = d.apply(Fn::Sqrt, x, x, x); break;
                        case ScalarOpcode::Sin: scalar = d.apply(Fn::Sin, x, x, x); break;
                        case ScalarOpcode::Cos: scalar = d.apply(Fn::Cos, x, x, x); break;
                        default: return "a predicate";
                        }
                        put(previous, scalar, false);
                        havePrevious = true;
                        haveScalar = true;
                    }
                    if (haveScalar && op.ScalarClamp()) scalar = d.apply(Fn::Clamp, scalar, scalar, scalar);

                    const uint32_t vwm = op.VectorWriteMask(), swm = op.ScalarWriteMask();
                    if (!op.IsExport())
                    {
                        if (op.VectorDestRelative() || op.ScalarDestRelative()) return "relative addressing";
                        if (haveVector)
                        {
                            T* const to = d.temp(op.VectorDest());
                            for (uint32_t c = 0; c < 4; c++)
                                if ((vwm >> c) & 1) put(to[c], vector[c], false);
                        }
                        if (haveScalar && swm)
                        {
                            T* const to = d.temp(op.ScalarDest());
                            for (uint32_t c = 0; c < 4; c++)
                                if ((swm >> c) & 1) put(to[c], scalar, retained);
                        }
                    }
                    else if (op.VectorDest() == kExportPosition)
                    {
                        const uint32_t scalarMask = op.ScalarResultMask();
                        const uint32_t zero = op.ConstantZeroMask(), one = op.ConstantOneMask();
                        for (uint32_t c = 0; c < 4; c++)
                        {
                            if (haveVector && ((vectorMask >> c) & 1)) put(position[c], vector[c], false);
                            if (haveScalar && ((scalarMask >> c) & 1)) put(position[c], scalar, retained);
                            if ((zero >> c) & 1) put(position[c], d.literal(0.0), false);
                            if ((one >> c) & 1) put(position[c], d.literal(1.0), false);
                        }
                    }
                }
            }
            return nullptr;
        }

        // Which instructions the position's x, y and w hear of: the ones that
        // write a register component, or the scalar an instruction hands the
        // next, that a needed one after them reads. Backwards over the
        // program; nothing is ever taken off the list of what is read but
        // that scalar, at an instruction that always sets it -- so the list
        // may hold more than the least it could, never less. Then forwards:
        // the blocks that have to be gone through, a number for it all, the
        // constants and the booleans it reads, and the bound.
        void Slice(Program& p)
        {
            uint8_t live[64] = {};
            bool livePrevious = false;
            bool constants[256] = {};
            const auto read = [&](const Alu& op, uint32_t i, uint32_t components) {
                const Source s = SourceOf(op, i);
                uint32_t from = 0;
                for (uint32_t c = 0; c < 4; c++)
                    if ((components >> c) & 1) from |= 1u << op.SwizzledComponent(s.swizzle, c);
                if (s.temp) live[s.reg & 63] |= uint8_t(from);
                else constants[s.reg & 255] = true;
            };
            for (size_t b = p.blocks.size(); b-- > 0;)
            {
                const Program::Block& block = p.blocks[b];
                for (uint32_t n = block.count; n-- > 0;)
                {
                    Program::Step& step = p.steps[block.first + n];
                    if (step.fetch)
                    {
                        const Fetch f{ step.w0, step.w1, step.w2 };
                        uint32_t writes = 0;
                        if (f.Opcode() != FetchOpcode::VertexFetch) writes = 15;
                        else
                            for (uint32_t c = 0; c < 4; c++)
                                if (f.DestComponent(c) < 6) writes |= 1u << c;
                        step.needed = (live[f.DestRegister() & 63] & writes) != 0;
                        continue;
                    }
                    const Alu op{ step.w0, step.w1, step.w2 };
                    const ScalarOpcode code = op.Scalar();
                    const bool retained = code == ScalarOpcode::RetainPrev;
                    uint32_t vector = 0;        // the vector result's components that are read
                    bool scalar = false;
                    if (!op.IsExport())
                    {
                        vector = op.VectorWriteMask() & live[op.VectorDest() & 63];
                        scalar = (op.ScalarWriteMask() & live[op.ScalarDest() & 63]) != 0;
                    }
                    else if (op.VectorDest() == kExportPosition)
                    {
                        constexpr uint32_t kAsked = 0xB;    // x, y and w
                        vector = op.VectorResultMask() & kAsked;
                        scalar = (op.ScalarResultMask() & kAsked) != 0;
                    }
                    if (!retained)
                    {
                        // It sets the scalar the next instruction may take.
                        if (livePrevious) scalar = true;
                        if (!block.conditional) livePrevious = false;
                    }
                    if (vector)
                    {
                        const VectorOpcode v = op.Vector();
                        switch (v)
                        {
                        case VectorOpcode::Dp4: read(op, 1, 15); read(op, 2, 15); break;
                        case VectorOpcode::Dp3: read(op, 1, 7); read(op, 2, 7); break;
                        case VectorOpcode::Dp2Add: read(op, 1, 3); read(op, 2, 3); read(op, 3, 1); break;
                        case VectorOpcode::Max4: read(op, 1, 15); break;
                        default:
                            for (uint32_t i = 1; i <= VectorOperandCount(v); i++) read(op, i, vector);
                            break;
                        }
                    }
                    if (scalar && retained) livePrevious = true;
                    else if (scalar)
                    {
                        if (code >= ScalarOpcode::Mulsc0 && code <= ScalarOpcode::Subsc1)
                        {
                            constants[op.SourceRegister(3) & 255] = true;
                            live[op.ScalarConstantFormTemp() & 63] |=
                                uint8_t(1u << op.SwizzledComponent(op.SourceSwizzle(3), 0));
                        }
                        else read(op, 3, 8 | (VectorOperandCount(op.Vector()) == 3 ? 4 : 1));
                        if (code == ScalarOpcode::AddsPrev || code == ScalarOpcode::SubsPrev ||
                            code == ScalarOpcode::MulsPrev || code == ScalarOpcode::MulsPrev2)
                            livePrevious = true;
                    }
                    step.needed = vector || scalar;
                }
            }

            uint32_t arithmetic = 0, slot = 0, stride = 0;
            ptrdiff_t addressBlock = -1;
            std::vector<uint32_t> resolved(p.steps.size(), 0);
            for (size_t b = 0; b < p.blocks.size(); b++)
            {
                Program::Block& block = p.blocks[b];
                for (uint32_t n = 0; n < block.count; n++)
                {
                    const Program::Step& step = p.steps[block.first + n];
                    if (step.fetch)
                    {
                        const Fetch f{ step.w0, step.w1, step.w2 };
                        if (f.Opcode() == FetchOpcode::VertexFetch)
                        {
                            if (!f.IsMiniFetch())
                            {
                                slot = f.VertexFetchSlot();
                                stride = f.Stride();
                                addressBlock = ptrdiff_t(b);
                            }
                            // A mini fetch reads at the last whole fetch's
                            // address: that fetch's block is gone through
                            // for it, though nothing of it may be needed.
                            else if (step.needed && addressBlock >= 0)
                                p.blocks[size_t(addressBlock)].needed = true;
                            resolved[block.first + n] = slot | stride << 8 | 1u << 31;
                        }
                    }
                    if (!step.needed) continue;
                    block.needed = true;
                    if (!step.fetch) arithmetic++;
                }
            }

            uint64_t number = 0x9E3779B97F4A7C15ull;
            const auto mix = [&](uint64_t value) {
                number = (number ^ value) * 0xFF51AFD7ED558CCDull;
                number ^= number >> 32;
            };
            for (const Program::Block& block : p.blocks)
            {
                if (!block.needed) continue;
                mix(0xB10Cull << 32 | uint64_t(block.conditional) | uint64_t(block.wanted) << 1 | uint64_t(block.boolean) << 8);
                if (block.conditional) p.booleansRead[(block.boolean / 32) & 7] |= 1u << (block.boolean % 32);
                for (uint32_t n = 0; n < block.count; n++)
                {
                    const Program::Step& step = p.steps[block.first + n];
                    if (!step.needed) continue;
                    mix(uint64_t(step.w0) | uint64_t(step.w1) << 32);
                    mix(uint64_t(step.w2) | uint64_t(step.fetch) << 32);
                    mix(resolved[block.first + n]);
                }
            }
            const Element& e = p.element;
            mix(uint64_t(e.slot) | uint64_t(e.stride) << 8 | uint64_t(e.offset) << 16 | uint64_t(e.format) << 40 |
                uint64_t(e.isSigned) << 48 | uint64_t(e.isInteger) << 49);
            p.slice = number;
            for (uint32_t reg = 0; reg < 256; reg++)
                if (constants[reg]) p.constantsRead.push_back(uint8_t(reg));
            p.bound = std::ldexp(8.0 * std::max(arithmetic, 16u) + 32.0, -23);
        }

        inline uint32_t HostDword(const uint8_t* at, uint32_t endian)
        {
            uint32_t raw;
            std::memcpy(&raw, at, 4);
            switch (endian)
            {
            case 1: return ((raw & 0x00FF00FFu) << 8) | ((raw >> 8) & 0x00FF00FFu);
            case 2: return __builtin_bswap32(raw);
            case 3: return (raw >> 16) | (raw << 16);
            default: return raw;
            }
        }

        float HalfToFloat(uint32_t half)
        {
            const uint32_t sign = (half >> 15) & 1, exponent = (half >> 10) & 31;
            uint32_t mantissa = half & 0x3FF, bits;
            if (exponent == 31) bits = 0x7F800000u | (mantissa << 13);
            else if (exponent) bits = ((exponent + 112) << 23) | (mantissa << 13);
            else if (!mantissa) bits = 0;
            else
            {
                uint32_t shift = 0;
                while (!(mantissa & 0x400)) { mantissa <<= 1; shift++; }
                bits = ((113 - shift) << 23) | ((mantissa & 0x3FF) << 13);
            }
            return std::bit_cast<float>(bits | (sign << 31));
        }

        // The planes a vertex is beyond, by the rows and their bound: bit 0
        // left, 1 right, 2 bottom, 3 top, 4 behind the eye. A comparison with
        // something that is not a number is false: no plane.
        inline uint32_t PlanesBeyond(const Map& map, uint32_t count, const float* e)
        {
            float x = map.x[count], y = map.y[count], w = map.w[count], t = map.bound[count];
            for (uint32_t i = 0; i < count; i++)
            {
                x += map.x[i] * e[i];
                y += map.y[i] * e[i];
                w += map.w[i] * e[i];
                t += map.bound[i] * std::fabs(e[i]);
            }
            return uint32_t(-x - w > t) | uint32_t(x - w > t) << 1 | uint32_t(-y - w > t) << 2 |
                   uint32_t(y - w > t) << 3 | uint32_t(-w > t) << 4;
        }

        // Each vertex's element through the rows, until the planes every one
        // so far is beyond are none: the draw is then in view, or across it,
        // and the vertices that took a plane away say so again later. A run
        // gone through to its end is beyond one plane, and its box is whole.
        template<class Decode>
        bool Scan(const Map& map, uint32_t count, const uint8_t* data, uint32_t vertices, uint32_t stride,
                  Found& found, Decode decode)
        {
            found.witnessCount = 0;
            found.boxed = false;
            uint32_t beyond = 31;
            float low[4], high[4];
            for (uint32_t i = 0; i < 4; i++) { low[i] = INFINITY; high[i] = -INFINITY; }
            for (uint32_t v = 0; v < vertices; v++, data += stride)
            {
                float e[4];
                decode(data, e);
                for (uint32_t i = 0; i < count; i++)
                {
                    low[i] = e[i] < low[i] ? e[i] : low[i];
                    high[i] = e[i] > high[i] ? e[i] : high[i];
                }
                const uint32_t still = beyond & PlanesBeyond(map, count, e);
                if (still == beyond) continue;
                found.witnesses[found.witnessCount++] = v;
                beyond = still;
                if (!beyond)
                {
                    found.scanned = v + 1;
                    return false;
                }
            }
            found.scanned = vertices;
            if (!vertices) return false;
            bool finite = true;
            for (uint32_t i = 0; i < count; i++)
            {
                finite = finite && std::isfinite(low[i]) && std::isfinite(high[i]);
                found.box.low[i] = low[i];
                found.box.high[i] = high[i];
            }
            found.boxed = finite;
            return true;
        }
    }

    ProgramPtr Analyse(const uint32_t* words, size_t count)
    {
        ProgramPtr out(new Program);
        Program& p = *out;
        std::memset(p.dense, 0, sizeof p.dense);

        std::vector<ControlFlow> flow;
        bool ended = false;
        for (size_t i = 0; i + 3 <= count && flow.size() < 512 && !ended; i += 3)
        {
            ControlFlow pair[2];
            UnpackControlFlow(words[i], words[i + 1], words[i + 2], pair[0], pair[1]);
            for (const ControlFlow& cf : pair)
            {
                flow.push_back(cf);
                if (cf.IsEnd()) { ended = true; break; }
            }
        }
        if (!ended) { p.refused = "control flow that does not end"; return out; }

        for (const ControlFlow& cf : flow)
        {
            const ControlFlowOpcode opcode = cf.Opcode();
            if (opcode == ControlFlowOpcode::Nop || opcode == ControlFlowOpcode::Alloc ||
                opcode == ControlFlowOpcode::MarkVsFetchDone)
                continue;
            const bool conditional = opcode == ControlFlowOpcode::CondExec || opcode == ControlFlowOpcode::CondExecEnd;
            if (!conditional && opcode != ControlFlowOpcode::Exec && opcode != ControlFlowOpcode::ExecEnd)
            {
                p.refused = "control flow other than a line of blocks";
                return out;
            }
            Program::Block block;
            block.conditional = conditional;
            block.boolean = cf.BoolAddress();
            block.wanted = cf.PredicateCondition();
            block.first = uint32_t(p.steps.size());
            block.count = cf.Count();
            for (uint32_t n = 0; n < block.count; n++)
            {
                const size_t at = (size_t(cf.Address()) + n) * 3;
                if (at + 3 > count) { p.refused = "a program cut short"; return out; }
                p.steps.push_back({ words[at], words[at + 1], words[at + 2], cf.IsFetch(n) });
            }
            p.blocks.push_back(block);
        }

        // The elements the program fetches, in its order: the position is
        // looked for in each.
        std::vector<Element> candidates;
        {
            uint32_t slot = 0, stride = 0;
            bool haveAddress = false;
            for (const Program::Step& step : p.steps)
            {
                if (!step.fetch) continue;
                const Fetch f{ step.w0, step.w1, step.w2 };
                if (f.Opcode() != FetchOpcode::VertexFetch) continue;
                if (!f.IsMiniFetch())
                {
                    slot = f.VertexFetchSlot();
                    stride = f.Stride();
                    haveAddress = true;
                }
                Layout layout{};
                if (!haveAddress || !stride || slot >= 96 || f.Offset() < 0 || !LayoutOf(f.VertexFormat(), layout))
                    continue;
                if (uint32_t(f.Offset()) + layout.dwords > stride) continue;
                bool reads = false;
                for (uint32_t c = 0; c < 4; c++) reads = reads || f.DestComponent(c) < layout.count;
                if (!reads) continue;
                const Element element{ slot, stride, uint32_t(f.Offset()), f.VertexFormat(), f.SignedComponents(),
                                       f.IntegerComponents(), layout.count, layout.dwords };
                const bool had = std::any_of(candidates.begin(), candidates.end(), [&](const Element& e) {
                    return e.slot == element.slot && e.stride == element.stride && e.offset == element.offset &&
                           e.format == element.format && e.isSigned == element.isSigned &&
                           e.isInteger == element.isInteger;
                });
                if (!had) candidates.push_back(element);
            }
        }

        const char* why = "a position that reads no vertex data";
        for (const Element& candidate : candidates)
        {
            Classes classes;
            Class position[4];
            // What stops the walk stops it whichever element is asked after.
            if (const char* stopped = Walk(p, &candidate, nullptr, classes, position))
            {
                p.refused = stopped;
                return out;
            }
            // x, y and w; the depth is not asked.
            const Class worst = std::max({ position[0], position[1], position[3] });
            const bool reads = position[0] == kAffine || position[1] == kAffine || position[3] == kAffine;
            if (worst == kOther || !reads)
            {
                why = "a position that is not affine in one fetched element";
                continue;
            }
            p.element = candidate;
            for (uint32_t reg = 0; reg < 64; reg++)
                if (classes.named[reg]) p.dense[reg] = uint8_t(p.temps++);
            Slice(p);
            return out;
        }
        p.refused = why;
        return out;
    }

    namespace
    {
        bool RowsOf(const Program& program, const float* constants, const uint32_t* booleans, Map& map, bool sliced)
        {
            if (program.refused[0]) return false;
            Values values(program, constants);
            Probe position[4];
            if (Walk(program, &program.element, booleans, values, position, sliced)) return false;
            const uint32_t count = program.element.count;
            constexpr uint32_t kOf[3] = { 0, 1, 3 };
            float* const rows[3] = { map.x, map.y, map.w };
            double atZero = 0.0;
            bool numbers = true;
            for (uint32_t k = 0; k < 3; k++)
            {
                const Probe& of = position[kOf[k]];
                rows[k][count] = float(of.v[0]);
                atZero += of.m[0];
                for (uint32_t i = 0; i < count; i++) rows[k][i] = float(of.v[i + 1] - of.v[0]);
                for (uint32_t i = 0; i <= count; i++) numbers = numbers && std::isfinite(rows[k][i]);
            }
            map.bound[count] = float(atZero * program.bound);
            for (uint32_t i = 0; i < count; i++)
            {
                double size = 0.0;
                for (uint32_t k = 0; k < 3; k++)
                    size += std::max(0.0, position[kOf[k]].m[i + 1] - position[kOf[k]].m[0]);
                map.bound[i] = float(size * program.bound);
            }
            for (uint32_t i = 0; i <= count; i++) numbers = numbers && std::isfinite(map.bound[i]);
            // What a row has no component for is nothing, so that two maps
            // of the same rows are the same bytes.
            for (uint32_t i = count + 1; i < 5; i++) map.x[i] = map.y[i] = map.w[i] = map.bound[i] = 0.0f;
            return numbers;
        }
    }

    bool MapFor(const Program& program, const float* constants, const uint32_t* booleans, Map& map)
    {
        return RowsOf(program, constants, booleans, map, true);
    }

    bool MapForWhole(const Program& program, const float* constants, const uint32_t* booleans, Map& map)
    {
        return RowsOf(program, constants, booleans, map, false);
    }

    bool KeyFor(const Program& program, const float* constants, const uint32_t* booleans, Key& key)
    {
        if (program.refused[0] || program.constantsRead.size() > kKeyConstants) return false;
        key.slice = program.slice;
        uint32_t count = 0;
        for (const uint8_t reg : program.constantsRead)
        {
            std::memcpy(&key.words[count], constants + size_t(reg) * 4, 16);
            count += 4;
        }
        for (uint32_t i = 0; i < 8; i++)
            if (program.booleansRead[i]) key.words[count++] = booleans[i] & program.booleansRead[i];
        key.count = count;
        return true;
    }

    uint32_t ConstantsRead(const Program& program, const uint8_t*& registers)
    {
        registers = program.constantsRead.data();
        return uint32_t(program.constantsRead.size());
    }

    bool ReadsBooleans(const Program& program)
    {
        for (const uint32_t mask : program.booleansRead)
            if (mask) return true;
        return false;
    }

    void SliceOf(const Program& program, uint32_t& needed, uint32_t& all)
    {
        needed = 0;
        all = uint32_t(program.steps.size());
        for (const Program::Step& step : program.steps) needed += step.needed;
    }

    namespace
    {
        // The reading of one vertex's element, by its format, handed to `use`.
        template<class Use>
        bool Decoding(const Element& element, uint32_t endian, Use use)
        {
            const uint32_t count = element.count;
            Layout layout{};
            if (!LayoutOf(element.format, layout) || !count || count > 4) return false;
            if (layout.kind == 1)
                return use([=](const uint8_t* at, float* e) {
                    for (uint32_t i = 0; i < count; i++) e[i] = std::bit_cast<float>(HostDword(at + 4 * i, endian));
                });
            if (element.format == 26 && element.isSigned && element.isInteger)
                return use([=](const uint8_t* at, float* e) {
                    const uint32_t low = HostDword(at, endian), high = HostDword(at + 4, endian);
                    e[0] = float(int16_t(low));
                    e[1] = float(int16_t(low >> 16));
                    e[2] = float(int16_t(high));
                    e[3] = float(int16_t(high >> 16));
                });
            const bool isSigned = element.isSigned, isInteger = element.isInteger;
            return use([=](const uint8_t* at, float* e) {
                uint32_t dword[4] = {};
                for (uint32_t i = 0; i < layout.dwords; i++) dword[i] = HostDword(at + 4 * i, endian);
                for (uint32_t i = 0; i < count; i++)
                {
                    const uint32_t width = layout.width[i];
                    const uint32_t field = width == 32 ? dword[layout.word[i]]
                                                       : (dword[layout.word[i]] >> layout.shift[i]) & ((1u << width) - 1u);
                    if (layout.kind == 2) { e[i] = HalfToFloat(field); continue; }
                    double most;
                    float value;
                    if (isSigned)
                    {
                        const int32_t whole = width == 32 || !(field & (1u << (width - 1)))
                                                  ? int32_t(field) : int32_t(field) - int32_t(1u << width);
                        value = float(whole);
                        most = double((uint64_t(1) << (width - 1)) - 1);
                    }
                    else
                    {
                        value = float(field);
                        most = double((uint64_t(1) << width) - 1);
                    }
                    e[i] = isInteger ? value : value * float(1.0 / most);
                }
            });
        }
    }

    bool IndexWindow(const uint8_t* indices, uint32_t count, bool wide, uint32_t& lowest, uint32_t& highest)
    {
        if (wide)
        {
            uint32_t low = 0xFFFFFFFFu, high = 0;
            for (uint32_t i = 0; i < count; i++)
            {
                uint32_t value;
                std::memcpy(&value, indices + size_t(i) * 4, 4);
                value = __builtin_bswap32(value);
                low = value < low ? value : low;
                high = value > high ? value : high;
            }
            lowest = low;
            highest = high;
            return count && high != 0xFFFFFFFFu;
        }
        uint16_t low = 0xFFFF, high = 0;
        uint32_t i = 0;
#if defined(__aarch64__)
        // Eight a step, as the draw's own pass over them (EncodeIndices16):
        // the compiler leaves the loop below an index a step.
        if (count >= 8)
        {
            uint16x8_t lows = vdupq_n_u16(0xFFFF), highs = vdupq_n_u16(0);
            for (; i + 8 <= count; i += 8)
            {
                const uint16x8_t value = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(indices + size_t(i) * 2)));
                lows = vminq_u16(lows, value);
                highs = vmaxq_u16(highs, value);
            }
            low = vminvq_u16(lows);
            high = vmaxvq_u16(highs);
        }
#endif
        for (; i < count; i++)
        {
            uint16_t value;
            std::memcpy(&value, indices + size_t(i) * 2, 2);
            value = __builtin_bswap16(value);
            low = value < low ? value : low;
            high = value > high ? value : high;
        }
        lowest = low;
        highest = high;
        return count && high != 0xFFFF;
    }

    bool AllOutside(const Map& map, const Element& element, const uint8_t* data, uint32_t vertices,
                    uint32_t endian, Found& found)
    {
        found.scanned = 0;
        found.witnessCount = 0;
        found.boxed = false;
        return Decoding(element, endian, [&](auto decode) {
            return Scan(map, element.count, data, vertices, element.stride * 4, found, decode);
        });
    }

    bool AllOutside(const Map& map, const Element& element, const uint8_t* data, uint32_t vertices,
                    uint32_t endian, uint32_t& scanned)
    {
        Found found;
        const bool outside = AllOutside(map, element, data, vertices, endian, found);
        scanned = found.scanned;
        return outside;
    }

    bool Decode(const Element& element, const uint8_t* vertex, uint32_t endian, float e[4])
    {
        return Decoding(element, endian, [&](auto decode) {
            decode(vertex, e);
            return true;
        });
    }

    uint32_t Beyond(const Map& map, uint32_t count, const float e[4]) { return PlanesBeyond(map, count, e); }

    uint32_t BoxBeyond(const Map& map, uint32_t count, const Box& box)
    {
        // A vertex is beyond a plane when g(e) > t(e): g the plane's side of
        // the position, a row over the element, and t the bound, which grows
        // with each component's size. g - t is a line less a fold in each
        // component, so over a box its least is at an end of each.
        uint32_t planes = 0;
        for (uint32_t plane = 0; plane < 5; plane++)
        {
            const auto row = [&](uint32_t i) {
                const double x = map.x[i], y = map.y[i], w = map.w[i];
                switch (plane)
                {
                case 0: return -x - w;
                case 1: return x - w;
                case 2: return -y - w;
                case 3: return y - w;
                default: return -w;
                }
            };
            double least = row(count) - double(map.bound[count]);
            for (uint32_t i = 0; i < count; i++)
            {
                const double g = row(i), b = map.bound[i], low = box.low[i], high = box.high[i];
                least += std::min(g * low - b * std::fabs(low), g * high - b * std::fabs(high));
            }
            if (least > 0.0) planes |= 1u << plane;
        }
        return planes;
    }

    bool PositionOf(const Map& map, const Element& element, const uint8_t* vertex, uint32_t endian, float position[4])
    {
        return Decoding(element, endian, [&](auto decode) {
            const uint32_t count = element.count;
            float e[4];
            decode(vertex, e);
            float x = map.x[count], y = map.y[count], w = map.w[count], t = map.bound[count];
            for (uint32_t i = 0; i < count; i++)
            {
                x += map.x[i] * e[i];
                y += map.y[i] * e[i];
                w += map.w[i] * e[i];
                t += map.bound[i] * std::fabs(e[i]);
            }
            position[0] = x;
            position[1] = y;
            position[2] = w;
            position[3] = t;
            return true;
        });
    }
}
