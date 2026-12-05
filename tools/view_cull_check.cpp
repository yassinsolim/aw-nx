// What MW2_VIEW_CULL would say of each draw of a dumped frame (MW2_DUMP_DRAWS), for
// checking the cull's arithmetic (runtime/gpu/view_cull.cpp) against the title's
// own programs run another way (tools/xenos_vertex_eval.py, by
// tools/view_cull_check.py). Linux or WSL, nothing but the one runtime file:
//
//     g++ -std=c++20 -O2 -I runtime -o view-cull-check tools/view_cull_check.cpp runtime/gpu/view_cull.cpp
//     view-cull-check <draws.bin> <dir of vertex_<hash>.ucode>  > verdicts.tsv
//
// A line a draw: its number, vertex program, whether the program can be culled
// by (or why not), the element its position is affine in, the verdict, the
// vertices scanned, and the position's rows and rounding bound for the draw.
#include "../runtime/gpu/view_cull.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace
{
    std::vector<uint8_t> ReadAll(const std::string& path)
    {
        std::vector<uint8_t> data;
        if (std::FILE* f = std::fopen(path.c_str(), "rb"))
        {
            std::fseek(f, 0, SEEK_END);
            data.resize(size_t(std::ftell(f)));
            std::fseek(f, 0, SEEK_SET);
            if (std::fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
            std::fclose(f);
        }
        return data;
    }
    uint32_t U32(const std::vector<uint8_t>& data, size_t at)
    {
        uint32_t v;
        std::memcpy(&v, data.data() + at, 4);
        return v;
    }
    uint64_t U64(const std::vector<uint8_t>& data, size_t at)
    {
        uint64_t v;
        std::memcpy(&v, data.data() + at, 8);
        return v;
    }
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: view-cull-check <draws.bin> <shader dir>\n");
        return 2;
    }
    const std::vector<uint8_t> data = ReadAll(argv[1]);
    if (data.size() < 32 || std::memcmp(data.data(), "AWDL", 4) != 0 || U32(data, 4) != 3)
    {
        std::fprintf(stderr, "%s: not a draw dump of version 3\n", argv[1]);
        return 2;
    }
    std::map<uint64_t, gpu::view_cull::ProgramPtr> programs;
    size_t at = 32;
    while (at + 4 <= data.size())
    {
        const uint32_t ordinal = U32(data, at);
        at += 4;
        if (ordinal == 0xFFFFFFFFu) break;
        const uint64_t vs = U64(data, at);
        const uint32_t count = U32(data, at + 16);
        at += 20;
        // The head's words, in DumpDraw's order.
        const uint32_t primitive = U32(data, at), indexCount = U32(data, at + 4), lowest = U32(data, at + 16),
                       highest = U32(data, at + 20), rectangles = U32(data, at + 28);
        at += size_t(count) * 4;
        at += 4;                                    // the constants' base
        const float* constants = reinterpret_cast<const float*>(data.data() + at);
        at += 4096;
        const uint32_t* booleans = reinterpret_cast<const uint32_t*>(data.data() + at);
        at += 32 + 128;
        const uint32_t fetches = U32(data, at);
        at += 4;
        struct Window { uint32_t pair, endian, stride, first, dwords; size_t bytes; };
        std::vector<Window> windows;
        for (uint32_t i = 0; i < fetches; i++)
        {
            Window w{ U32(data, at), U32(data, at + 8), U32(data, at + 16), U32(data, at + 24), U32(data, at + 28),
                      at + 32 };
            at += 32 + size_t(w.dwords) * 4;
            windows.push_back(w);
        }
        const uint32_t indexBytes = U32(data, at);
        at += 4 + indexBytes;

        auto found = programs.find(vs);
        if (found == programs.end())
        {
            char name[64];
            std::snprintf(name, sizeof name, "/vertex_%016llx.ucode", (unsigned long long)vs);
            const std::vector<uint8_t> code = ReadAll(std::string(argv[2]) + name);
            std::vector<uint32_t> words(code.size() / 4);
            for (size_t i = 0; i < words.size(); i++)
            {
                std::memcpy(&words[i], code.data() + i * 4, 4);
                words[i] = __builtin_bswap32(words[i]);
            }
            found = programs.emplace(vs, gpu::view_cull::Analyse(words.data(), words.size())).first;
        }
        const gpu::view_cull::Program& program = *found->second;
        const gpu::view_cull::Element& element = gpu::view_cull::ElementOf(program);
        const char* state = gpu::view_cull::Refused(program);
        bool culled = false, mapped = false;
        uint32_t scanned = 0;
        gpu::view_cull::Map map{};
        if (!state[0])
        {
            state = "no window";
            if (primitive < 4 || primitive > 6 || rectangles || indexCount < 3) state = "not triangles";
            else
                for (const Window& w : windows)
                {
                    if (w.pair != element.slot || w.stride != element.stride) continue;
                    const uint64_t from = uint64_t(lowest) * element.stride + element.offset;
                    const uint64_t to = uint64_t(highest) * element.stride + element.offset + element.dwords;
                    if (from < w.first || to > uint64_t(w.first) + w.dwords) { state = "window short"; break; }
                    state = "no map";
                    mapped = gpu::view_cull::MapFor(program, constants, booleans, map);
                    if (!mapped) break;
                    state = "ok";
                    culled = gpu::view_cull::AllOutside(map, element, data.data() + w.bytes + (from - w.first) * 4,
                                                        highest - lowest + 1, w.endian, scanned);
                    break;
                }
        }
        std::printf("%u\t%016llX\t%s\t%u\t%u\t%u\t%u\t%d\t%d\t%u\t%d\t%u", ordinal, (unsigned long long)vs, state,
                    element.slot, element.stride, element.offset, element.format, int(element.isSigned),
                    int(element.isInteger), element.count, int(culled), scanned);
        for (const float* row : { map.x, map.y, map.w, map.bound })
            for (uint32_t i = 0; i < 5; i++) std::printf("\t%.9g", mapped ? double(row[i]) : 0.0);
        std::printf("\n");
    }
    return 0;
}
