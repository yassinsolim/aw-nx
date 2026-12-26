// MW2_TIME_PASSES: where the GPU's time goes inside a frame (renderer_state.h).
//
// A timestamp is written at the bottom of the pipe after each rendering
// instance ends and before the next begins: the GPU writes it once everything
// before it is done, so the time between two is the work between them. A
// pass's barrier out waits for the pass, so passes do not overlap much and the
// split is close to what each costs. Uploads and copies between passes go to
// "between passes".
//
// MW2_TIME_DRAWS=1, with it: a pass's time by the draws in it. A timestamp is
// written inside the pass wherever the vertex shader, its form or whether
// colour is written changes from one draw to the next -- a change of pipeline,
// which ends a run of joined draws anyway, so the frame is drawn with the
// hardware draws it had -- and the time up to it is the group's before it,
// with its draws, their indices and the vertices their indices span. The
// groups are a table after the passes', and each group's time is in its
// pass's row as well.
//
// MW2_TIME_STATS=1, with it: what the chip counted over the frame's rendering
// instances (a pipeline statistics query each, begun and ended by the
// recorder where it begins and ends the instance) -- the vertices and
// primitives it was handed, the times it ran a vertex shader, the primitives
// that reached and left its clipper, the times it ran a pixel shader.
#include "renderer_state.h"
#include "gpu_time.h"
#include "../../log.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        constexpr uint32_t kMarks = 4096;   // a slot's, a submission at most
        constexpr uint16_t kBetween = 0;
        constexpr uint16_t kNoParent = UINT16_MAX;
        constexpr uint32_t kStatQueries = 256;   // a slot's: one a rendering instance
        constexpr uint32_t kStatCounters = 6;

        struct Label
        {
            std::string name;
            uint64_t ticks = 0, instances = 0, draws = 0;
            uint64_t lateZ = 0, lateForAlphaTestOff = 0;
            // A group of a pass's draws (MW2_TIME_DRAWS): the pass it is in,
            // and what its draws were.
            uint16_t parent = kNoParent;
            uint64_t made = 0, indices = 0, vertices = 0;
        };

        struct Times
        {
            bool on = false;
            std::chrono::steady_clock::time_point from;
            VkQueryPool pool = VK_NULL_HANDLE;
            double nanosecondsPerTick = 1.0;
            uint64_t mask = ~0ull;
            // What each mark of a slot's submission closes, and the draws
            // made since the mark before.
            std::vector<uint16_t> labels[kFrameSlots];
            std::vector<uint32_t> draws[kFrameSlots];
            uint32_t slot = 0;
            uint64_t drawsAtMark = 0;
            std::vector<Label> table;
            std::map<std::string, uint16_t> byName;
            uint16_t open = kBetween;   // the label of the pass open, kBetween when none
            bool counting = false;
            uint64_t framesAtStart = 0, submissions = 0;
            std::vector<uint64_t> results;
            // MW2_TIME_PASSES_EVERY=<seconds>: the table that often as well,
            // each over the frames since the one before.
            unsigned every = 0;
            std::chrono::steady_clock::time_point printed;
            // MW2_TIME_PASSES_EACH (or MW2_TIME_PASSES_ORDER): a target's
            // passes are told apart by their place among its passes in the
            // frame; how many of each target's this frame has opened so far.
            bool each = false;
            std::map<uint16_t, uint32_t> openedThisFrame;
            // MW2_TIME_DRAWS: the group of draws open in the pass, by what
            // its draws share, and its label; 0 for none.
            bool groups = false;
            uint64_t group = 0;
            uint16_t groupLabel = kBetween;
            // The groups whose first draw the log has described.
            std::map<std::string, bool> described;
            // MW2_TIME_STATS: the chip's own counts, summed over the frames
            // counted.
            VkQueryPool stats = VK_NULL_HANDLE;
            uint64_t counted[kStatCounters]{};
            // MW2_PLAY_TURN: the arm the frames counted were drawn by, and
            // the one the next frame begins.
            std::string arm, nextArm;
            bool armDue = false;
        } t;

        // MW2_TIME_STATS, the recorder's side: the slot whose queries the
        // instances being recorded take, how many each slot's submission has
        // taken, and whether one is open.
        struct RecorderStats
        {
            VkQueryPool pool = VK_NULL_HANDLE;
            uint32_t slot = 0;
            bool open = false;
            std::atomic<uint32_t> taken[kFrameSlots]{};
        } s;

        uint16_t LabelFor(const std::string& name, uint16_t parent = kNoParent)
        {
            const auto [at, added] = t.byName.emplace(name, uint16_t(t.table.size()));
            if (added)
            {
                t.table.push_back(Label{ name });
                t.table.back().parent = parent;
            }
            return at->second;
        }

        void Mark(uint16_t label)
        {
            std::vector<uint16_t>& labels = t.labels[t.slot];
            if (labels.size() >= kMarks) return;
            const VkQueryPool pool = t.pool;
            const uint32_t query = t.slot * kMarks + uint32_t(labels.size());
            labels.push_back(label);
            t.draws[t.slot].push_back(uint32_t(g.draws - t.drawsAtMark));
            t.drawsAtMark = g.draws;
            Record([=](VkCommandBuffer command) {
                vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, query);
            });
        }

        // The group of draws open in the pass ends here: the time up to this
        // mark is its own.
        void CloseGroup()
        {
            if (!t.group) return;
            Mark(t.groupLabel);
            t.group = 0;
        }

        // The slot's last submission is done: its marks are all written.
        void Collect(uint32_t slot)
        {
            std::vector<uint16_t>& labels = t.labels[slot];
            std::vector<uint32_t>& draws = t.draws[slot];
            if (labels.size() > 1 && t.counting)
            {
                t.results.resize(labels.size());
                if (vkGetQueryPoolResults(g.device, t.pool, slot * kMarks, uint32_t(labels.size()),
                                          t.results.size() * sizeof(uint64_t), t.results.data(), sizeof(uint64_t),
                                          VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
                {
                    for (size_t i = 1; i < labels.size(); i++)
                    {
                        Label& label = t.table[labels[i]];
                        const uint64_t ticks = (t.results[i] - t.results[i - 1]) & t.mask;
                        label.ticks += ticks;
                        label.draws += draws[i];
                        // A group's time and draws are its pass's as well.
                        if (label.parent != kNoParent)
                        {
                            t.table[label.parent].ticks += ticks;
                            t.table[label.parent].draws += draws[i];
                        }
                        else if (labels[i] != kBetween) label.instances++;
                    }
                    t.submissions++;
                }
            }
            labels.clear();
            draws.clear();
            if (!t.stats) return;
            const uint32_t taken = s.taken[slot].exchange(0, std::memory_order_acq_rel);
            if (!taken || !t.counting) return;
            std::vector<uint64_t> counts(size_t(taken) * kStatCounters);
            if (vkGetQueryPoolResults(g.device, t.stats, slot * kStatQueries, taken, counts.size() * sizeof(uint64_t),
                                      counts.data(), kStatCounters * sizeof(uint64_t),
                                      VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
                return;
            for (uint32_t query = 0; query < taken; query++)
                for (uint32_t counter = 0; counter < kStatCounters; counter++)
                    t.counted[counter] += counts[size_t(query) * kStatCounters + counter];
        }

        void PrintPassTimes()
        {
            const uint64_t frames = std::max<uint64_t>(1, g.frames - t.framesAtStart);
            uint64_t all = 0;
            for (const Label& label : t.table) if (label.parent == kNoParent) all += label.ticks;
            std::vector<const Label*> order, groups;
            for (const Label& label : t.table)
                if (label.ticks) (label.parent == kNoParent ? order : groups).push_back(&label);
            const auto longest = [](const Label* a, const Label* b) { return a->ticks > b->ticks; };
            std::sort(order.begin(), order.end(), longest);
            std::sort(groups.begin(), groups.end(), longest);
            auto ms = [](uint64_t ticks) { return double(ticks) * t.nanosecondsPerTick / 1e6; };
            // Under MW2_PLAY_TURN a table is one arm's: it ends where the arm
            // does, but for the frames then on their way through the chip.
            if (!t.arm.empty()) LOGI("renderer: the passes below were drawn by %s", t.arm.c_str());
            LOGI("renderer: the GPU's passes over %llu frames (%llu submissions): %.2f ms a frame",
                 (unsigned long long)frames, (unsigned long long)t.submissions, ms(all) / double(frames));
            for (const Label* label : order)
                LOGI("renderer:   %6.2f ms a frame %5.1f%%  %6.1f passes %7.1f draws %6.1f late-Z %6.1f only-alpha-off  %s",
                     ms(label->ticks) / double(frames), 100.0 * double(label->ticks) / double(std::max<uint64_t>(all, 1)),
                     double(label->instances) / double(frames), double(label->draws) / double(frames),
                     double(label->lateZ) / double(frames), double(label->lateForAlphaTestOff) / double(frames),
                     label->name.c_str());
            // The groups of draws inside the passes: a triangle list's
            // indices are three a triangle, and the vertices are those its
            // draws' indices span, counted once a draw.
            for (const Label* label : groups)
                LOGI("renderer: group %7.3f ms a frame, %6.1f draws, %9.0f indices, %9.0f vertices, %6.1f ns an index:"
                     " %s", ms(label->ticks) / double(frames), double(label->made) / double(frames),
                     double(label->indices) / double(frames), double(label->vertices) / double(frames),
                     label->indices ? double(label->ticks) * t.nanosecondsPerTick / double(label->indices) : 0.0,
                     label->name.c_str());
            if (t.stats)
                LOGI("renderer: the chip's own counts a frame: %.0f vertices and %.0f primitives handed to it,"
                     " a vertex shader run %.0f times, %.0f primitives into its clipper and %.0f out of it,"
                     " a pixel shader run %.0f times",
                     double(t.counted[0]) / double(frames), double(t.counted[1]) / double(frames),
                     double(t.counted[2]) / double(frames), double(t.counted[3]) / double(frames),
                     double(t.counted[4]) / double(frames), double(t.counted[5]) / double(frames));
        }
    }

    void StartPassTimes()
    {
        const uint64_t seconds = diag::Number("MW2_TIME_PASSES", UINT64_MAX);
        if (seconds == UINT64_MAX) return;
        uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(g.physical, &families, nullptr);
        std::vector<VkQueueFamilyProperties> properties(families);
        vkGetPhysicalDeviceQueueFamilyProperties(g.physical, &families, properties.data());
        VkPhysicalDeviceProperties device{};
        vkGetPhysicalDeviceProperties(g.physical, &device);
        const uint32_t family = vk::pipeline::QueueFamily();
        const uint32_t bits = family < families ? properties[family].timestampValidBits : 0;
        if (!bits) { LOGW("renderer: MW2_TIME_PASSES: the queue keeps no time"); return; }
        t.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
        t.nanosecondsPerTick = vk::gpu_time::NanosecondsPerTick(device.limits);
        VkQueryPoolCreateInfo queries{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queries.queryCount = kFrameSlots * kMarks;
        if (vkCreateQueryPool(g.device, &queries, nullptr, &t.pool) != VK_SUCCESS) return;
        t.table.push_back(Label{ "between passes: copies, resolves, clears, uploads" });
        t.from = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        t.every = unsigned(diag::Number("MW2_TIME_PASSES_EVERY"));
        t.each = diag::Flag("MW2_TIME_PASSES_EACH") || diag::Number("MW2_TIME_PASSES_ORDER") != 0;
        t.groups = diag::Flag("MW2_TIME_DRAWS");
        if (diag::Flag("MW2_TIME_STATS") && vk::pipeline::PipelineStatistics())
        {
            VkQueryPoolCreateInfo counts{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            counts.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
            counts.queryCount = kFrameSlots * kStatQueries;
            counts.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_VERTICES_BIT |
                                        VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_PRIMITIVES_BIT |
                                        VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT |
                                        VK_QUERY_PIPELINE_STATISTIC_CLIPPING_INVOCATIONS_BIT |
                                        VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT |
                                        VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
            if (vkCreateQueryPool(g.device, &counts, nullptr, &t.stats) != VK_SUCCESS) t.stats = VK_NULL_HANDLE;
        }
        t.on = true;
        LOGI("renderer: timing the GPU's passes from %llu s into the run (MW2_TIME_PASSES)%s%s",
             (unsigned long long)seconds, t.groups ? ", and the groups of draws in them (MW2_TIME_DRAWS)" : "",
             t.stats ? ", with the chip's own counts (MW2_TIME_STATS)" : "");
    }

    void PassTimesBegin(uint32_t slot)
    {
        if (!t.on) return;
        Collect(slot);
        const bool turn = t.armDue;
        if (!t.counting && std::chrono::steady_clock::now() >= t.from)
        {
            t.counting = true;
            t.framesAtStart = g.frames;
            t.printed = std::chrono::steady_clock::now();
        }
        else if (t.counting && (turn || (t.every && std::chrono::steady_clock::now() - t.printed >=
                                                        std::chrono::seconds(t.every))))
        {
            PrintPassTimes();
            for (Label& label : t.table)
                label.ticks = label.instances = label.draws = label.lateZ = label.lateForAlphaTestOff =
                    label.made = label.indices = label.vertices = 0;
            for (uint64_t& count : t.counted) count = 0;
            t.framesAtStart = g.frames;
            t.submissions = 0;
            t.printed = std::chrono::steady_clock::now();
        }
        if (turn)
        {
            t.arm = t.nextArm;
            t.armDue = false;
        }
        t.slot = slot;
        t.open = kBetween;
        t.group = 0;
        t.openedThisFrame.clear();
        const VkQueryPool pool = t.pool, stats = t.stats;
        Record([=](VkCommandBuffer command) {
            vkCmdResetQueryPool(command, pool, slot * kMarks, kMarks);
            if (!stats) return;
            vkCmdResetQueryPool(command, stats, slot * kStatQueries, kStatQueries);
            s.pool = stats;
            s.slot = slot;
            s.taken[slot].store(0, std::memory_order_release);
        });
        Mark(kBetween);
    }

    void PassTimesOpen(const Target& colour, uint32_t samples)
    {
        if (!t.on) return;
        CloseGroup();
        Mark(kBetween);
        char name[96];
        std::snprintf(name, sizeof name, "%ux%u %ux %s", colour.width * colour.scale, colour.height * colour.scale,
                      samples, gpu::ColorTargetFormatName(colour.guestFormat) ?: "?");
        t.open = LabelFor(name);
        if (t.each)
        {
            // One expensive pass among a target's several (a post effect
            // among the HUD's) is lost in their sum.
            const uint32_t place = ++t.openedThisFrame[t.open];
            std::snprintf(name + std::strlen(name), sizeof name - std::strlen(name), ", its pass %u of the frame", place);
            t.open = LabelFor(name);
        }
    }

    void PassTimesClose()
    {
        if (!t.on || t.open == kBetween) return;
        CloseGroup();
        Mark(t.open);
        t.open = kBetween;
    }

    void PassTimesBetween()
    {
        if (!t.on) return;
        CloseGroup();
        Mark(kBetween);
    }

    void PassTimesArm(const char* arm)
    {
        if (!t.on) return;
        t.nextArm = arm;
        t.armDue = true;
    }

    // Counted when the draw is recorded, which is before its frame's times
    // come back; near enough for a table over many frames.
    void PassTimesNoteDraw(bool lateZ, bool lateForAlphaTestOff)
    {
        if (!t.on || !t.counting || t.open == kBetween) return;
        Label& label = t.table[t.open];
        label.lateZ += lateZ;
        label.lateForAlphaTestOff += lateForAlphaTestOff;
    }

    void PassTimesDraw(uint64_t vertexShader, uint32_t forms, bool depthOnly, uint32_t indices, uint32_t vertices,
                       const DrawWhat& what)
    {
        if (!t.on || !t.groups || t.open == kBetween) return;
        // Never 0: the lowest bit says a group is open.
        const uint64_t group = ((vertexShader ^ (uint64_t(forms) * 0x9E3779B97F4A7C15ull) ^
                                 (uint64_t(t.open) << 48)) & ~3ull) | (depthOnly ? 2u : 0u) | 1u;
        if (group != t.group)
        {
            CloseGroup();
            char name[200];
            std::snprintf(name, sizeof name, "%s | vs %016llX %s form %08X", t.table[t.open].name.c_str(),
                          (unsigned long long)vertexShader, depthOnly ? "depth " : "colour", forms);
            t.groupLabel = LabelFor(name, t.open);
            t.group = group;
            // Once for each group: what the first of its draws is. The
            // registers are the title's own (RB_DEPTHCONTROL, RB_BLENDCONTROL0
            // or the pass-through blend of a draw without colour,
            // PA_SU_SC_MODE_CNTL).
            if (bool& said = t.described[name]; !said)
            {
                said = true;
                LOGI("renderer: draw group %s: its first draw has ps %016llX, primitive %u, %s, depth control %08X,"
                     " blend control %08X, mode control %08X",
                     name, (unsigned long long)what.pixelShader, what.primitive,
                     what.indexBits == 0 ? "no indices"
                         : what.indexBits == 32 ? "32-bit indices"
                         : what.keptIndices ? "16-bit indices drawn as they are" : "16-bit indices drawn as 32-bit",
                     what.depthControl, what.blendControl, what.modeControl);
            }
        }
        if (!t.counting) return;
        Label& label = t.table[t.groupLabel];
        label.made++;
        label.indices += indices;
        label.vertices += vertices;
    }

    void PassTimesMark(const char* format, ...)
    {
        if (!t.on) return;
        CloseGroup();
        char name[96];
        va_list arguments;
        va_start(arguments, format);
        std::vsnprintf(name, sizeof name, format, arguments);
        va_end(arguments);
        Mark(LabelFor(name));
    }

    // On the recorder, as it begins and ends a rendering instance.
    void PassStatsBegin(VkCommandBuffer command)
    {
        if (!s.pool || s.open) return;
        const uint32_t taken = s.taken[s.slot].load(std::memory_order_relaxed);
        if (taken >= kStatQueries) return;
        vkCmdBeginQuery(command, s.pool, s.slot * kStatQueries + taken, 0);
        s.open = true;
    }

    void PassStatsEnd(VkCommandBuffer command)
    {
        if (!s.open) return;
        const uint32_t taken = s.taken[s.slot].load(std::memory_order_relaxed);
        vkCmdEndQuery(command, s.pool, s.slot * kStatQueries + taken);
        s.taken[s.slot].store(taken + 1, std::memory_order_release);
        s.open = false;
    }

    // With the device idle.
    void StopPassTimes()
    {
        if (!t.on) return;
        for (uint32_t slot = 0; slot < kFrameSlots; slot++) Collect(slot);
        PrintPassTimes();
        vkDestroyQueryPool(g.device, t.pool, nullptr);
        if (t.stats) vkDestroyQueryPool(g.device, t.stats, nullptr);
        t.pool = VK_NULL_HANDLE;
        t.stats = VK_NULL_HANDLE;
        s.pool = VK_NULL_HANDLE;
        t.on = false;
    }
}

#endif
