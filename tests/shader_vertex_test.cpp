// Packed vertex fields: the emitted signed extracts, conversions and scales,
// with every 2/8/10/11/16-bit value and the 32-bit boundaries checked exactly.
#include "../runtime/gpu/vulkan/shader_translator.h"
#include "../runtime/gpu/vulkan/spirv.h"

#include <array>
#include <bit>
#include <cstdio>
#include <map>
#include <vector>

namespace
{
    int g_checks = 0, g_failed = 0;
    void Check(bool ok, const char* what)
    {
        ++g_checks;
        if (!ok) { ++g_failed; std::printf("FAILED: %s\n", what); }
    }
    struct Format
    {
        uint32_t number, count;
        std::array<uint32_t, 4> widths, offsets;
    };
    constexpr Format kFormats[] = {
        {6, 4, {8, 8, 8, 8}, {0, 8, 16, 24}},
        {7, 4, {10, 10, 10, 2}, {0, 10, 20, 30}},
        {16, 3, {11, 11, 10, 0}, {0, 11, 22, 0}},
        {17, 3, {10, 11, 11, 0}, {0, 10, 21, 0}},
        {25, 2, {16, 16, 0, 0}, {0, 16, 0, 0}},
        {26, 4, {16, 16, 16, 16}, {0, 16, 0, 16}},
        {33, 1, {32, 0, 0, 0}, {}},
        {34, 2, {32, 32, 0, 0}, {}},
        {35, 4, {32, 32, 32, 32}, {}},
    };
    struct Extract { uint32_t id, offset, width; };

    shader::Translation Make(const Format& format, bool integer, bool sign, bool texels)
    {
        // One exece containing a full vertex fetch from slot 0 into r1.
        // No title code or data is involved.
        const uint32_t code[] = {
            0x00011001, 0x00002000, 0,
            0x00081000, 0x688u | (uint32_t(sign) << 12) | (uint32_t(integer) << 13) | (format.number << 16), 8,
        };
        return shader::Translate(shader::Type::Vertex, code, std::size(code), false,
                                 shader::PixelRecord::Subgroup, shader::PixelConstants::Uniform,
                                 texels ? shader::VertexOrder::Host : shader::VertexOrder::Guest,
                                 texels ? shader::VertexArena::Texels : shader::VertexArena::Storage,
                                 shader::PixelArena::Texels, shader::VertexConstants::Uniform,
                                 shader::form::kFormed | shader::form::kNoWindow);
    }

    void Packed(const Format& format, bool integer, bool sign, bool texels)
    {
        const auto translated = Make(format, integer, sign, texels);
        Check(translated.ok, "packed vertex format translates");
        if (!translated.ok) return;
        std::map<uint32_t, uint32_t> constants, converted;
        std::map<uint32_t, float> scales;
        std::vector<Extract> fields;
        unsigned unsignedConversions = 0;
        for (size_t at = 5; at < translated.spirv.size();)
        {
            const uint32_t* w = translated.spirv.data() + at;
            const unsigned count = w[0] >> 16;
            if (!count || at + count > translated.spirv.size()) { Check(false, "valid instruction lengths"); return; }
            switch (spirv::Op(w[0] & 0xFFFF))
            {
            case spirv::Op::Constant: constants[w[2]] = w[3]; break;
            case spirv::Op::BitFieldSExtract:
                fields.push_back({w[2], constants.at(w[4]), constants.at(w[5])});
                break;
            case spirv::Op::ConvertSToF: converted[w[3]] = w[2]; break;
            case spirv::Op::ConvertUToF: ++unsignedConversions; break;
            case spirv::Op::FMul:
                if (const auto k = constants.find(w[4]); k != constants.end())
                    scales[w[3]] = std::bit_cast<float>(k->second);
                break;
            default: break;
            }
            at += count;
        }
        const unsigned expected = sign && format.widths[0] < 32 ? format.count : 0;
        Check(fields.size() == expected, "one signed extract per packed component, none for unsigned or whole words");
        Check(unsignedConversions == (sign ? 0 : format.count), "unsigned conversions remain unsigned");
        for (unsigned i = 0; i < fields.size() && i < format.count; ++i)
        {
            const Extract field = fields[i];
            Check(field.offset == format.offsets[i] && field.width == format.widths[i], "signed extract has the right range");
            const auto conversion = converted.find(field.id);
            Check(conversion != converted.end(), "signed extract converts as signed");
            if (conversion == converted.end()) continue;
            const auto scale = scales.find(conversion->second);
            const float expectedScale = float(1.0 / double((uint64_t(1) << (field.width - 1)) - 1));
            Check(integer ? scale == scales.end()
                          : scale != scales.end() && std::bit_cast<uint32_t>(scale->second) == std::bit_cast<uint32_t>(expectedScale),
                  "normalisation uses exactly the original reciprocal, and integers are not normalised");
            const float actualScale = scale == scales.end() ? 1.0f : scale->second;
            const uint32_t mask = (1u << field.width) - 1;
            bool same = true;
            for (uint32_t value = 0; value <= mask; ++value)
            {
                const uint32_t word = (value << field.offset) | (0xA5A5A5A5u & ~(mask << field.offset));
                // The previous mask/sign-test/subtract sequence, independently
                // compared with the signed SPIR-V field's two's-complement value.
                const int32_t previous = value & (1u << (field.width - 1))
                                       ? int32_t(int64_t(value) - (int64_t(1) << field.width)) : int32_t(value);
                const uint32_t bits = (word >> field.offset) & mask;
                const int32_t extracted = std::bit_cast<int32_t>(bits << (32 - field.width)) /
                                          int32_t(uint32_t(1) << (32 - field.width));
                const float before = float(previous) * (integer ? 1.0f : expectedScale);
                const float after = float(extracted) * actualScale;
                if (std::bit_cast<uint32_t>(before) != std::bit_cast<uint32_t>(after)) { same = false; break; }
            }
            Check(same, "all field values, including signed minimum, preserve the exact float bits");
        }
        // 32-bit fields still take the direct bitcast/conversion, not a
        // shift by 32 or a host integer subtraction that can overflow.
        if (sign && format.widths[0] == 32)
            Check(converted.size() == format.count + 1, "whole signed words keep their direct conversions and the vertex index");
    }
}

int main()
{
    for (const Format& format : kFormats)
        for (bool integer : {false, true})
            for (bool sign : {false, true})
                for (bool texels : {false, true}) Packed(format, integer, sign, texels);
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
