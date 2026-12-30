// MW2_LEAN_VS's modules (shader::form, runtime/gpu/vulkan/shader_translator.h):
// a vertex program translated for what it is drawn with, against the module
// that fits everything. The programs are tests/data/view_cull.vectors' (none
// a title's) and three put together here in the microcode's own encoding.
//
//   whole   the form that names every part is the module that fits
//           everything, word for word
//   outputs a form's module declares the interpolators its form names and no
//           others, the record's place and a point size only where the form
//           has them, and the position always
//   declared  the form that declares them all has all sixteen in its
//           interface and is otherwise its form without
//   stores  it stores to nothing it does not declare, and is the shorter
//           module
//   window  the form without the window transform is shorter again, by the
//           same count for every set of outputs
//   pixel   the pixel module made to take no record declares no input at all
//           for a program that reads none; a program that writes a colour, whose
//           scale and encoding are the record's, is refused that form
//   same    one form of one program is one module, whenever it is made
#include "../runtime/gpu/vulkan/shader_build.h"
#include "../runtime/gpu/vulkan/shader_translator.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    int g_failed = 0, g_checks = 0;
    void Check(bool ok, const std::string& name, const char* what)
    {
        g_checks++;
        if (ok) return;
        g_failed++;
        std::printf("FAILED %s: %s\n", name.c_str(), what);
    }

    // What a module declares and stores to, read from its words.
    struct Shape
    {
        std::set<uint32_t> outputLocations, inputLocations;   // of the variables with a location
        bool position = false, pointSize = false;
        bool storesOnlyDeclared = true;
        size_t words = 0, stores = 0;
    };

    Shape ShapeOf(const std::vector<uint32_t>& spirv)
    {
        constexpr uint32_t kOpVariable = 59, kOpStore = 62, kOpDecorate = 71, kOpAccessChain = 65;
        constexpr uint32_t kInput = 1, kOutput = 3, kFunction = 7;
        constexpr uint32_t kBuiltIn = 11, kLocation = 30, kPosition = 0, kPointSize = 1;
        Shape shape;
        shape.words = spirv.size();
        std::map<uint32_t, uint32_t> classOf, locationOf, builtInOf;
        std::set<uint32_t> known;          // every variable and every chain into one
        for (int pass = 0; pass < 2; pass++)
            for (size_t at = 5; at < spirv.size();)
            {
                const uint32_t count = spirv[at] >> 16, op = spirv[at] & 0xFFFF;
                if (!count) break;
                const uint32_t* w = &spirv[at];
                if (pass == 0)
                {
                    if (op == kOpVariable) { classOf[w[2]] = w[3]; known.insert(w[2]); }
                    else if (op == kOpAccessChain) known.insert(w[2]);
                    else if (op == kOpDecorate && w[2] == kLocation) locationOf[w[1]] = w[3];
                    else if (op == kOpDecorate && w[2] == kBuiltIn) builtInOf[w[1]] = w[3];
                }
                else if (op == kOpStore)
                {
                    shape.stores++;
                    if (!known.count(w[1])) shape.storesOnlyDeclared = false;
                }
                at += count;
            }
        for (const auto& [id, storage] : classOf)
        {
            if (storage == kFunction) continue;
            if (const auto location = locationOf.find(id); location != locationOf.end())
            {
                if (storage == kOutput) shape.outputLocations.insert(location->second);
                if (storage == kInput) shape.inputLocations.insert(location->second);
            }
            if (const auto builtIn = builtInOf.find(id); builtIn != builtInOf.end() && storage == kOutput)
            {
                if (builtIn->second == kPosition) shape.position = true;
                if (builtIn->second == kPointSize) shape.pointSize = true;
            }
        }
        return shape;
    }

    struct Program
    {
        std::string name;
        std::vector<uint32_t> words;
    };

    // How a console's build translates, and how the PC's does.
    struct Way
    {
        const char* name;
        shader::PixelConstants constants;
        shader::VertexOrder order;
        shader::VertexArena arena;
        shader::PixelArena pixels;
        shader::VertexConstants vertexConstants;
    };
    constexpr Way kWays[] = {
        { "arena", shader::PixelConstants::Arena, shader::VertexOrder::Guest, shader::VertexArena::Storage,
          shader::PixelArena::Storage, shader::VertexConstants::Arena },
        { "texels", shader::PixelConstants::Uniform, shader::VertexOrder::Host, shader::VertexArena::Texels,
          shader::PixelArena::Texels, shader::VertexConstants::Uniform },
        { "handles", shader::PixelConstants::Uniform, shader::VertexOrder::Host, shader::VertexArena::Texels,
          shader::PixelArena::Handles, shader::VertexConstants::Uniform },
    };

    shader::Translation Make(shader::Type type, const Program& program, const Way& way, uint32_t made)
    {
        return shader::Translate(type, program.words.data(), program.words.size(), false,
                                 shader::PixelRecord::Subgroup, way.constants, way.order, way.arena, way.pixels,
                                 way.vertexConstants, made);
    }

    constexpr uint32_t kRecordLocation = 16;       // bindings::kRecordLocation
    constexpr uint32_t kWhole = shader::form::kFormed | shader::form::kInterpolators | shader::form::kRecord |
                                shader::form::kPointSize;
}

int main()
{
    std::vector<Program> programs;
    {
        std::ifstream file(VIEW_CULL_VECTORS);
        std::string line, name;
        while (std::getline(file, line))
        {
            std::istringstream in(line);
            std::string word;
            in >> word;
            if (word == "case") in >> name;
            else if (word == "words")
            {
                size_t count = 0;
                in >> count;
                Program program{ name, {} };
                for (std::string hex; in >> hex;) program.words.push_back(uint32_t(std::strtoul(hex.c_str(), nullptr, 16)));
                if (program.words.size() == count) programs.push_back(program);
            }
        }
    }
    Check(programs.size() >= 20, "vectors", "the programs of tests/data/view_cull.vectors were not read");

    // An `exece` of three instructions, each a `max` of a constant with
    // itself written whole to an export: the position, and interpolators 0
    // and 5.
    programs.push_back({ "exports", { 0x00003001, 0x00002000, 0x00000000,
                                      0xC80F803E, 0x00000000, 0x02000000,
                                      0xC80F8000, 0x00000000, 0x02010100,
                                      0xC80F8005, 0x00000000, 0x02020200 } });

    for (const Way& way : kWays)
        for (const Program& program : programs)
        {
            const std::string name = std::string(way.name) + "/" + program.name;
            const shader::Translation whole = Make(shader::Type::Vertex, program, way, 0);
            Check(whole.ok, name, "the module that fits everything was not made");
            if (!whole.ok) continue;
            const Shape wholeShape = ShapeOf(whole.spirv);
            Check(wholeShape.outputLocations.size() == 17 && wholeShape.position && wholeShape.pointSize, name,
                  "the module that fits everything does not write sixteen interpolators, the record, a point size "
                  "and the position");

            Check(Make(shader::Type::Vertex, program, way, kWhole).spirv == whole.spirv, name,
                  "whole: the form that names every part is another module");

            size_t saved = 0;
            for (const uint32_t mask : { 0x0000u, 0x0001u, 0x0021u, 0x8001u, 0x00FFu })
                for (const uint32_t parts : { 0u, shader::form::kRecord, shader::form::kPointSize,
                                              shader::form::kRecord | shader::form::kPointSize })
                {
                    const uint32_t made = shader::form::kFormed | mask | parts;
                    if (made == kWhole) continue;
                    const shader::Translation lean = Make(shader::Type::Vertex, program, way, made);
                    Check(lean.ok, name, "outputs: a form's module was not made");
                    if (!lean.ok) continue;
                    const Shape shape = ShapeOf(lean.spirv);
                    std::set<uint32_t> expected;
                    for (uint32_t i = 0; i < 16; i++) if (mask & (1u << i)) expected.insert(i);
                    if (parts & shader::form::kRecord) expected.insert(kRecordLocation);
                    Check(shape.outputLocations == expected, name, "outputs: the module's outputs are not its form's");
                    Check(shape.position, name, "outputs: a form's module writes no position");
                    Check(shape.pointSize == ((parts & shader::form::kPointSize) != 0), name,
                          "outputs: the point size is not as the form has it");
                    Check(lean.interpolatorMask == mask, name, "outputs: the translation names other interpolators");
                    Check(shape.storesOnlyDeclared, name, "stores: a store to something the module does not declare");
                    Check(shape.words < wholeShape.words, name, "stores: a form's module is not the shorter");
                    Check(Make(shader::Type::Vertex, program, way, made).spirv == lean.spirv, name,
                          "same: one form made twice is two modules");

                    const shader::Translation all = Make(shader::Type::Vertex, program, way,
                                                         made | shader::form::kDeclared);
                    Check(all.ok, name, "declared: the form that declares every output was not made");
                    if (!all.ok) continue;
                    const Shape allShape = ShapeOf(all.spirv);
                    std::set<uint32_t> every;
                    for (uint32_t i = 0; i < 16; i++) every.insert(i);
                    if (parts & shader::form::kRecord) every.insert(kRecordLocation);
                    Check(allShape.outputLocations == every, name, "declared: not every output is declared");
                    Check(all.interpolatorMask == mask, name, "declared: it writes others than its form names");
                    Check(allShape.stores == shape.stores, name, "declared: it stores more than its form does");

                    const shader::Translation still = Make(shader::Type::Vertex, program, way,
                                                           made | shader::form::kNoWindow);
                    Check(still.ok, name, "window: the form without the window transform was not made");
                    if (!still.ok) continue;
                    const Shape stillShape = ShapeOf(still.spirv);
                    Check(stillShape.outputLocations == expected && stillShape.position, name,
                          "window: leaving the window transform out changed the outputs");
                    Check(still.spirv.size() < lean.spirv.size(), name,
                          "window: the form without the window transform is not the shorter");
                    const size_t by = lean.spirv.size() - still.spirv.size();
                    Check(!saved || saved == by, name, "window: the transform is not the same code in every form");
                    saved = by;
                }
        }

    // The pixel shader of a draw that writes no colour, and one that writes
    // a constant to the first colour.
    const Program none{ "no pixel", { std::begin(vk::shaders::kNoPixelCode), std::end(vk::shaders::kNoPixelCode) } };
    const Program colour{ "colour", { 0x00001001, 0x00002000, 0x00000000, 0xC80F8000, 0x00000000, 0x02000000 } };
    for (const Way& way : kWays)
    {
        const std::string name = std::string(way.name) + "/pixel";
        const shader::Translation whole = Make(shader::Type::Pixel, none, way, 0);
        const shader::Translation plain = Make(shader::Type::Pixel, none, way, shader::form::kFormed);
        Check(whole.ok && plain.ok, name, "pixel: the program that does nothing was not made");
        if (whole.ok && plain.ok)
        {
            Check(ShapeOf(whole.spirv).inputLocations == std::set<uint32_t>{ kRecordLocation }, name,
                  "pixel: the module that fits everything does not take the record alone");
            Check(ShapeOf(plain.spirv).inputLocations.empty(), name, "pixel: the plain module takes an input");
            Check(plain.spirv.size() < whole.spirv.size(), name, "pixel: the plain module is not the shorter");
        }
        Check(Make(shader::Type::Pixel, colour, way, 0).ok, name, "pixel: the program that writes a colour was not made");
        Check(!Make(shader::Type::Pixel, colour, way, shader::form::kFormed).ok, name,
              "pixel: a program that writes a colour was made to take no record");
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
