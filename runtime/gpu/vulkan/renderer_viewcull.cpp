// MW2_VIEW_CULL=1: a draw whose every vertex lies beyond one plane of the view
// is not made (gpu/view_cull.h has the arithmetic and why it is exact; this
// is which draws are asked, where their vertices are, and the count of it).
//
// Asked after the draw's pass is open and before anything of the draw is
// copied: the passes of a frame are what they were, and a draw left out costs
// neither its indices' conversion nor its vertex windows' copy. Off unless the
// switch is set.
//
// MW2_VIEW_CULL_TURN=<frames> has it and nothing take turns every so many world
// frames, each second's report line saying which and each turn's end a line
// of what the turn left out: a comparison within one run, on one held view.
// MW2_VIEW_CULL_LEAST=<triangles> leaves draws of fewer alone (0: none are).
#include "renderer_state.h"
#include "../view_cull.h"
#include "../../env.h"
#include "../../guest.h"
#include "../../kernel/physical.h"
#include "../../log.h"
#include "../../report.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        // A frame's worth, summed over the frames of a turn or of the run.
        struct Tally
        {
            uint64_t frames = 0;
            uint64_t asked = 0;         // draws that came by
            uint64_t looked = 0;        // of those, the ones a verdict was sought for
            uint64_t refused = 0;       // whose program's position the cull cannot follow
            uint64_t left = 0;          // left out
            uint64_t triangles = 0;     // of the draws left out
            uint64_t scans = 0, vertices = 0, indices = 0;
            uint64_t nanoseconds = 0;   // of one draw in kTimed, times kTimed

            void Add(const Tally& other)
            {
                frames += other.frames; asked += other.asked; looked += other.looked; refused += other.refused;
                left += other.left; triangles += other.triangles; scans += other.scans; vertices += other.vertices;
                indices += other.indices; nanoseconds += other.nanoseconds;
            }
        };

        struct ViewCull
        {
            bool chosen = false;        // MW2_VIEW_CULL
            bool on = false;            // now: the turn's
            uint32_t clocked = 0;
            bool said = false;
            uint32_t turn = 0, turned = 0, least = 0;
            Tally now, total;
            std::unordered_map<uint64_t, gpu::view_cull::ProgramPtr> programs;
            uint64_t lastHash = 0;
            const gpu::view_cull::Program* last = nullptr;
        };
        ViewCull g_cull;

        const gpu::view_cull::Program& ProgramOf(const DrawCall& call)
        {
            if (g_cull.last && g_cull.lastHash == call.vertexHash) return *g_cull.last;
            auto found = g_cull.programs.find(call.vertexHash);
            if (found == g_cull.programs.end())
            {
                found = g_cull.programs.emplace(call.vertexHash,
                                                gpu::view_cull::Analyse(call.vertexCode, call.vertexWords)).first;
                if constexpr (diag::kOn)
                {
                    const gpu::view_cull::Program& program = *found->second;
                    const gpu::view_cull::Element& element = gpu::view_cull::ElementOf(program);
                    if (gpu::view_cull::Usable(program))
                        LOGK("view cull: vertex program %016llX: its position is affine in fetch constant %u's element at"
                             " +%u of %u bytes (format %u)", (unsigned long long)call.vertexHash, element.slot,
                             element.offset * 4, element.stride * 4, element.format);
                    else
                        LOGK("view cull: vertex program %016llX is left alone: %s", (unsigned long long)call.vertexHash,
                             gpu::view_cull::Refused(program));
                }
            }
            g_cull.lastHash = call.vertexHash;
            g_cull.last = found->second.get();
            return *g_cull.last;
        }

        bool Outside(const gpu::RegisterFile& r, const DrawCall& call, const VkRect2D& scissor, uint32_t triangles)
        {
            ViewCull& s = g_cull;
            // Clip coordinates through the whole viewport transform, the
            // console's usual: a program that emits window coordinates is
            // not one to ask.
            if ((r[gpu::PA_CL_VTE_CNTL] & 0x73Fu) != 0x43Fu) return false;
            // Nothing drawn outside the viewport may reach a pixel: a chip
            // need not clip to the viewport's sides where the scissor is
            // wider than it.
            const float xScale = std::fabs(std::bit_cast<float>(r[gpu::PA_CL_VPORT_XSCALE]));
            const float xOffset = std::bit_cast<float>(r[gpu::PA_CL_VPORT_XSCALE + 1]);
            const float yScale = std::fabs(std::bit_cast<float>(r[gpu::PA_CL_VPORT_XSCALE + 2]));
            const float yOffset = std::bit_cast<float>(r[gpu::PA_CL_VPORT_XSCALE + 3]);
            if (!(float(scissor.offset.x) >= xOffset - xScale - 0.5f &&
                  float(scissor.offset.x) + float(scissor.extent.width) <= xOffset + xScale + 0.5f &&
                  float(scissor.offset.y) >= yOffset - yScale - 0.5f &&
                  float(scissor.offset.y) + float(scissor.extent.height) <= yOffset + yScale + 0.5f))
                return false;

            const gpu::view_cull::Program& program = ProgramOf(call);
            if (!gpu::view_cull::Usable(program))
            {
                s.now.refused++;
                return false;
            }
            s.now.looked++;
            const gpu::view_cull::Element& element = gpu::view_cull::ElementOf(program);
            const uint32_t* fetch = &r.values[gpu::kConstantBaseFetch + element.slot * 2];
            if ((fetch[0] & 3) != 3) return false;
            const uint32_t declared = (fetch[1] >> 2) & 0xFFFFFF;
            const uint32_t va = kernel::FromPhysical(fetch[0] & ~3u);
            if (!va || !declared) return false;

            uint32_t lowest = 0, highest = call.indexCount - 1;
            if (call.indexed)
            {
                if (!call.indexAddress) return false;
                const uint8_t* indices = guest::Base() + guest::Fold(call.indexAddress);
                s.now.indices += call.indexCount;
                if (!gpu::view_cull::IndexWindow(indices, call.indexCount, call.index32, lowest, highest))
                    return false;
            }
            // The whole window inside what the fetch constant declares.
            if (uint64_t(highest) * element.stride + element.offset + element.dwords > declared) return false;

            const uint32_t base = std::min(gpu::ConstantWindow{ r[gpu::SQ_VS_CONST] }.Base(), 256u);
            gpu::view_cull::Map map;
            if (!gpu::view_cull::MapFor(program, reinterpret_cast<const float*>(&r.values[gpu::kConstantBaseAlu + base * 4]),
                                        &r.values[gpu::kConstantBaseBool], map))
                return false;
            uint32_t scanned = 0;
            const bool outside = gpu::view_cull::AllOutside(
                map, element,
                guest::Base() + guest::Fold(va) + (size_t(lowest) * element.stride + element.offset) * 4,
                highest - lowest + 1, fetch[1] & 3, scanned);
            s.now.scans++;
            s.now.vertices += scanned;
            if (outside)
            {
                s.now.left++;
                s.now.triangles += triangles;
            }
            return outside;
        }

        void Say(const char* what, const Tally& t)
        {
            if (!t.frames) return;
            const double frames = double(t.frames);
            char time[64];
            std::snprintf(time, sizeof time, "; %.3f ms a frame asking", double(t.nanoseconds) / 1e6 / frames);
            LOGI("view cull: %s, %llu frames: %.1f draws and %.0f triangles a frame left out; of %.1f draws a frame %.1f"
                 " were looked at and %.1f have a program it cannot follow; %.1f scans of %.0f vertices and %.0f indices"
                 " a frame%s", what, (unsigned long long)t.frames, double(t.left) / frames,
                 double(t.triangles) / frames, double(t.asked) / frames, double(t.looked) / frames,
                 double(t.refused) / frames, double(t.scans) / frames, double(t.vertices) / frames,
                 double(t.indices) / frames, time);
        }
    }

    void StartViewCull()
    {
        ViewCull& s = g_cull;
        s.turn = uint32_t(env::Number("MW2_VIEW_CULL_TURN"));
        s.chosen = env::Flag("MW2_VIEW_CULL") || (s.turn && !env::Text("MW2_VIEW_CULL"));
        s.on = s.chosen;
        s.least = uint32_t(env::Number("MW2_VIEW_CULL_LEAST"));
        if (s.chosen)
            LOGI("renderer: MW2_VIEW_CULL: a draw whose every vertex is beyond one plane of the view is not made%s",
                 s.turn ? ", in turn with every draw made (MW2_VIEW_CULL_TURN)" : "");
    }

    bool ViewCulled(const gpu::RegisterFile& r, const DrawCall& call, const VkRect2D& scissor)
    {
        ViewCull& s = g_cull;
        if (!s.on) return false;
        s.now.asked++;
        // Triangles in lists, strips and fans. A rectangle's fourth corner is
        // not one of its vertices, and points and lines have a size.
        if (call.primitive < 4 || call.primitive > 6 || call.indexCount < 3) return false;
        const uint32_t triangles = call.primitive == 4 ? call.indexCount / 3 : call.indexCount - 2;
        if (triangles < s.least) return false;
        // Its time by one draw in eight, the eight going round the frame's
        // draws: a clock read a draw would be a share of what is measured.
        constexpr uint32_t kTimed = 8;
        if (++s.clocked % kTimed) return Outside(r, call, scissor, triangles);
        const auto from = std::chrono::steady_clock::now();
        const bool outside = Outside(r, call, scissor, triangles);
        s.now.nanoseconds += kTimed * uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - from).count());
        return outside;
    }

    void ViewCullFrame(bool world)
    {
        // The switches are read at the first frame's end: the frames before
        // the world is drawn have nothing to leave out.
        static const bool started = (StartViewCull(), true);
        (void)started;
        ViewCull& s = g_cull;
        if (!s.chosen || !world) return;
        if (s.turn && !s.said)
        {
            s.said = true;
            report::Variant(s.on ? "view cull on" : "view cull off");
        }
        if (s.on) s.now.frames++;
        // Which draws of the next frame are timed: another eighth each frame,
        // in no order, so that a held frame's draws all come to be.
        s.clocked = uint32_t((g.frames * 0x9E3779B97F4A7C15ull) >> 40);
        if (!s.turn)
        {
            // A line every so many world frames, for a run that is not ended
            // by itself and so has no report.
            constexpr uint64_t kEvery = 600;
            if (s.now.frames < kEvery) return;
            char what[64];
            std::snprintf(what, sizeof what, "to frame %llu", (unsigned long long)g.frames);
            Say(what, s.now);
            s.total.Add(s.now);
            s.now = Tally{};
            return;
        }
        if (++s.turned < s.turn) return;
        s.turned = 0;
        char what[64];
        std::snprintf(what, sizeof what, "a turn %s to frame %llu", s.on ? "on" : "off", (unsigned long long)g.frames);
        if (s.on)
        {
            Say(what, s.now);
            s.total.Add(s.now);
            s.now = Tally{};
        }
        else LOGI("view cull: %s", what);
        s.on = !s.on;
        report::Variant(s.on ? "view cull on" : "view cull off");
    }

    void ReportViewCull()
    {
        ViewCull& s = g_cull;
        if (!s.chosen) return;
        s.total.Add(s.now);
        s.now = Tally{};
        Say("in all", s.total);
    }
}

#endif  // MW2_HAVE_VULKAN
