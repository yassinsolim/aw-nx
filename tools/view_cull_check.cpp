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
// vertices scanned, the position's rows and rounding bound for the draw, then
// whether the box of its window alone says it is out, how many vertices showed
// a kept draw in view, the number of its rows' key and a number for the rows
// themselves (the same for two draws whose rows are the same bytes). On stderr, each
// program's slice at first sight, and at the end what must be none: draws
// whose rows by the slice are not the rows by the whole program, draws the box
// leaves out that the vertices keep, kept draws whose witnesses do not say so.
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
    uint32_t asked = 0, sliceDiffers = 0, boxWrong = 0, witnessWrong = 0, boxOut = 0, out = 0, unkeyed = 0;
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
            const gpu::view_cull::Program& fresh = *found->second;
            if (gpu::view_cull::Usable(fresh))
            {
                uint32_t needed = 0, all = 0;
                gpu::view_cull::SliceOf(fresh, needed, all);
                const uint8_t* registers = nullptr;
                const uint32_t read = gpu::view_cull::ConstantsRead(fresh, registers);
                gpu::view_cull::Key key;
                const bool keyed = gpu::view_cull::KeyFor(fresh, constants, booleans, key);
                std::fprintf(stderr, "program %016llX: slice %016llX, %u of %u instructions, constants", (unsigned long long)vs,
                             (unsigned long long)(keyed ? key.slice : 0), needed, all);
                for (uint32_t i = 0; i < read; i++) std::fprintf(stderr, " c%u", registers[i]);
                std::fprintf(stderr, "%s%s\n", gpu::view_cull::ReadsBooleans(fresh) ? ", booleans" : "",
                             keyed ? "" : " (too many for a key)");
            }
        }
        const gpu::view_cull::Program& program = *found->second;
        const gpu::view_cull::Element& element = gpu::view_cull::ElementOf(program);
        const char* state = gpu::view_cull::Refused(program);
        bool culled = false, mapped = false, boxed = false;
        uint32_t scanned = 0, witnesses = 0;
        uint64_t slice = 0;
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
                    asked++;
                    gpu::view_cull::Map whole{};
                    if (!gpu::view_cull::MapForWhole(program, constants, booleans, whole) ||
                        std::memcmp(&whole, &map, sizeof map) != 0)
                        sliceDiffers++;
                    gpu::view_cull::Key key;
                    if (gpu::view_cull::KeyFor(program, constants, booleans, key))
                    {
                        // The key's own number: its slice and what it reads.
                        slice = key.slice;
                        for (uint32_t i = 0; i < key.count; i++) slice = (slice ^ key.words[i]) * 0x100000001B3ull;
                    }
                    else unkeyed++;
                    const uint8_t* first = data.data() + w.bytes + (from - w.first) * 4;
                    const uint32_t vertices = highest - lowest + 1;
                    gpu::view_cull::Found found;
                    culled = gpu::view_cull::AllOutside(map, element, first, vertices, w.endian, found);
                    scanned = found.scanned;
                    out += culled;
                    // The box of the whole window, whatever the scan said.
                    gpu::view_cull::Box box;
                    bool numbers = true;
                    for (uint32_t v = 0; v < vertices; v++)
                    {
                        float e[4];
                        gpu::view_cull::Decode(element, first + size_t(v) * element.stride * 4, w.endian, e);
                        for (uint32_t i = 0; i < element.count; i++)
                        {
                            numbers = numbers && e[i] - e[i] == 0.0f;
                            box.low[i] = !v || e[i] < box.low[i] ? e[i] : box.low[i];
                            box.high[i] = !v || e[i] > box.high[i] ? e[i] : box.high[i];
                        }
                    }
                    boxed = numbers && gpu::view_cull::BoxBeyond(map, element.count, box) != 0;
                    boxOut += boxed;
                    if (boxed && !culled) boxWrong++;
                    // A run left out says its box, and it is the window's.
                    if (culled && numbers &&
                        !(found.boxed && std::memcmp(found.box.low, box.low, element.count * 4) == 0 &&
                          std::memcmp(found.box.high, box.high, element.count * 4) == 0))
                        boxWrong++;
                    if (!culled)
                    {
                        witnesses = found.witnessCount;
                        uint32_t beyond = 31;
                        for (uint32_t i = 0; i < found.witnessCount; i++)
                        {
                            float e[4];
                            gpu::view_cull::Decode(element, first + size_t(found.witnesses[i]) * element.stride * 4, w.endian, e);
                            beyond &= gpu::view_cull::Beyond(map, element.count, e);
                        }
                        if (beyond || !found.witnessCount) witnessWrong++;
                    }
                    break;
                }
        }
        std::printf("%u\t%016llX\t%s\t%u\t%u\t%u\t%u\t%d\t%d\t%u\t%d\t%u", ordinal, (unsigned long long)vs, state,
                    element.slot, element.stride, element.offset, element.format, int(element.isSigned),
                    int(element.isInteger), element.count, int(culled), scanned);
        for (const float* row : { map.x, map.y, map.w, map.bound })
            for (uint32_t i = 0; i < 5; i++) std::printf("\t%.9g", mapped ? double(row[i]) : 0.0);
        uint64_t content = 0xCBF29CE484222325ull;
        if (mapped)
            for (size_t i = 0; i < sizeof map; i++)
                content = (content ^ reinterpret_cast<const uint8_t*>(&map)[i]) * 0x100000001B3ull;
        std::printf("\t%d\t%u\t%016llX\t%016llX\n", int(boxed), witnesses, (unsigned long long)slice,
                    (unsigned long long)(mapped ? content : 0));
    }
    std::fprintf(stderr, "%u draws asked: %u out, %u of them by their window's box alone; %u without a key; rows by the slice"
                 " differ from the whole program's in %u, the box wrong in %u, the witnesses in %u\n", asked, out, boxOut,
                 unkeyed, sliceDiffers, boxWrong, witnessWrong);
    return sliceDiffers || boxWrong || witnessWrong ? 1 : 0;
}
