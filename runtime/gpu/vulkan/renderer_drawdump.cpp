// MW2_DUMP_DRAWS=<file>: one whole frame's draws with what each read, for
// counting on a PC what a frame is made of (tools/drawlist_report.py): the
// two programs, the primitive, the indices as the title holds them, the
// window of each vertex buffer the indices reach with its stride, the vertex
// program's constants, and the state that says where a vertex lands and
// whether its triangle is kept (viewport, scissor, culling, colour mask).
// MW2_DUMP_DRAWS_AFTER_SECONDS=<s>[,<s>...]: the first frame that begins
// that far into the run on MW2_CONSOLE's clock (unset: the first frame), and
// one more for each further second named, as `<file>.1`, `<file>.2`, ...:
// two states of one held view in one run, a console line between them. A
// diagnostic: nothing of it runs without the switch, and it is not in a
// build without diagnostics.
#include "renderer_state.h"
#include "../../console_queue.h"
#include "../../diagnostics.h"
#include "../../guest.h"
#include "../../kernel/physical.h"
#include "../../log.h"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        struct DrawDump
        {
            const char* path = nullptr;
            std::vector<double> after;
            size_t written = 0;
            std::FILE* file = nullptr;
            uint32_t draws = 0;
            bool done = false;
        };
        DrawDump& Dump()
        {
            static DrawDump dump = [] {
                DrawDump d;
                d.path = diag::Text("MW2_DUMP_DRAWS");
                for (const char* at = diag::Text("MW2_DUMP_DRAWS_AFTER_SECONDS"); at && *at; )
                {
                    char* end = nullptr;
                    const double seconds = std::strtod(at, &end);
                    if (end == at) break;
                    d.after.push_back(seconds);
                    at = *end == ',' ? end + 1 : end;
                }
                if (d.after.empty()) d.after.push_back(0.0);
                d.done = !d.path;
                return d;
            }();
            return dump;
        }

        void Put(std::FILE* f, const void* data, size_t size) { std::fwrite(data, 1, size, f); }
        void Put32(std::FILE* f, uint32_t v) { Put(f, &v, 4); }
        void Put64(std::FILE* f, uint64_t v) { Put(f, &v, 8); }
    }

    bool DumpingDraws()
    {
        if constexpr (!diag::kOn) return false;
        return Dump().file != nullptr;
    }

    // A frame is done: the dump begins at the first boundary past its
    // second and ends at the next.
    void DumpDrawsFrame(uint64_t frame, bool worldDrawn)
    {
        if constexpr (!diag::kOn) return;
        DrawDump& d = Dump();
        if (d.done) return;
        if (d.file)
        {
            // The trailer: a record of no draw, with the frame's verdict.
            Put32(d.file, 0xFFFFFFFFu);
            Put32(d.file, worldDrawn ? 1 : 0);
            std::fclose(d.file);
            d.file = nullptr;
            LOGI("renderer: MW2_DUMP_DRAWS: frame %llu written, %u draws, the world %s",
                 (unsigned long long)frame, d.draws, worldDrawn ? "drawn" : "not drawn");
            if (++d.written >= d.after.size()) { d.done = true; return; }
        }
        if (console::Elapsed() < d.after[d.written]) return;
        std::string name = d.path;
        if (d.written) name += "." + std::to_string(d.written);
        d.file = std::fopen(name.c_str(), "wb");
        if (!d.file)
        {
            LOGW("renderer: MW2_DUMP_DRAWS: cannot write %s", name.c_str());
            d.done = true;
            return;
        }
        d.draws = 0;
        Put(d.file, "AWDL", 4);
        Put32(d.file, 3);                       // the format's version
        Put64(d.file, frame + 1);
        Put32(d.file, g.scene.on ? g.scene.drawnWidth : 0);
        Put32(d.file, g.scene.on ? g.scene.drawnHeight : 0);
        Put32(d.file, g.scene.on ? g.scene.pitch : 0);
        Put32(d.file, 0);
    }

    // One draw that reached the recorder. `joins`: it is one hardware draw
    // with the draw before it.
    void DumpDraw(const gpu::RegisterFile& r, const DrawCall& call, const shader::Translation& program,
                  uint32_t lowestVertex, uint32_t highestVertex, bool depthOnly, uint32_t rectangles, bool joins)
    {
        DrawDump& d = Dump();
        std::FILE* const f = d.file;
        if (!f) return;
        Put32(f, d.draws++);
        Put64(f, call.vertexHash);
        Put64(f, call.pixelHash);
        const uint32_t head[] = {
            call.primitive, call.indexCount, call.indexed ? 1u : 0u, call.index32 ? 1u : 0u,
            lowestVertex, highestVertex, depthOnly ? 1u : 0u, rectangles, joins ? 1u : 0u,
            r[gpu::RB_SURFACE_INFO], r[gpu::RB_COLOR_INFO], r[gpu::RB_DEPTH_INFO], r[gpu::RB_MODECONTROL],
            r[gpu::RB_DEPTHCONTROL], r[gpu::RB_COLOR_MASK], r[gpu::PA_SU_SC_MODE_CNTL], r[gpu::RB_COLORCONTROL],
            r[gpu::SQ_PROGRAM_CNTL], r[gpu::PA_CL_VTE_CNTL], r[gpu::RB_BLENDCONTROL0],
            r[gpu::PA_SC_WINDOW_SCISSOR_TL], r[gpu::PA_SC_WINDOW_SCISSOR_BR],
            r[gpu::PA_CL_VPORT_XSCALE], r[gpu::PA_CL_VPORT_XSCALE + 1], r[gpu::PA_CL_VPORT_XSCALE + 2],
            r[gpu::PA_CL_VPORT_XSCALE + 3], r[gpu::PA_CL_VPORT_XSCALE + 4], r[gpu::PA_CL_VPORT_XSCALE + 5],
            // What the draw path has copied so far, by kind: a draw's own is
            // the difference from the draw before.
            uint32_t(g.arenaWritten[kArenaConstants]), uint32_t(g.arenaWritten[kArenaVertices]),
            uint32_t(g.arenaWritten[kArenaIndices]), uint32_t(g.arenaReused[kArenaVertices]),
            // Which mesh: where its indices are, a guest address.
            call.indexed ? call.indexAddress : 0u,
        };
        Put32(f, uint32_t(std::size(head)));
        Put(f, head, sizeof head);

        // The vertex program's float constants (its window of 256), the
        // boolean and the loop constants.
        const uint32_t base = std::min(gpu::ConstantWindow{ r[gpu::SQ_VS_CONST] }.Base(), 256u);
        Put32(f, base);
        Put(f, &r.values[gpu::kConstantBaseAlu + base * 4], 256 * 16);
        Put(f, &r.values[gpu::kConstantBaseBool], 8 * 4);
        Put(f, &r.values[gpu::kConstantBaseLoop], 32 * 4);

        // The window of each vertex buffer the program fetches from, as the
        // guest holds it.
        uint32_t fetches = 0;
        for (uint32_t i = 0; i < 3; i++) fetches += uint32_t(std::popcount(program.vertexFetchPairs[i]));
        Put32(f, fetches);
        for (uint32_t i = 0; i < 3; i++)
            for (uint32_t bits = program.vertexFetchPairs[i]; bits; bits &= bits - 1)
            {
                const uint32_t pair = i * 32 + uint32_t(std::countr_zero(bits));
                const uint32_t* source = &r.values[gpu::kConstantBaseFetch + pair * 2];
                const uint32_t stride = program.vertexFetchStride[pair], tail = program.vertexFetchTail[pair];
                const uint32_t declared = (source[1] >> 2) & 0xFFFFFF;
                const uint32_t physical = source[0] & ~3u;
                const uint32_t va = (source[0] & 3) == 3 ? kernel::FromPhysical(physical) : 0;
                const uint32_t count = rectangles ? rectangles * 3 : highestVertex + 1;
                const uint64_t from = rectangles ? 0 : uint64_t(lowestVertex) * stride;
                const uint64_t to = std::min<uint64_t>(uint64_t(count - 1) * stride + tail, declared);
                const uint32_t dwords = va && to > from ? uint32_t(to - from) : 0;
                const uint32_t entry[] = { pair, physical, source[1] & 3, declared, stride, tail, uint32_t(from), dwords };
                Put(f, entry, sizeof entry);
                if (dwords) Put(f, guest::Base() + guest::Fold(va) + from * 4, size_t(dwords) * 4);
            }

        // The indices, as the guest holds them.
        const uint32_t indexBytes = call.indexed ? call.indexCount * (call.index32 ? 4u : 2u) : 0;
        Put32(f, indexBytes);
        if (indexBytes) Put(f, guest::Base() + guest::Fold(call.indexAddress), indexBytes);
    }
}

#endif  // MW2_HAVE_VULKAN
