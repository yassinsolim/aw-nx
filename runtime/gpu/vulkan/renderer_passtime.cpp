// MW2_TIME_PASSES: where the GPU's time goes inside a frame (renderer_state.h).
//
// A timestamp is written at the bottom of the pipe after each rendering
// instance ends and before the next begins: the GPU writes it once everything
// before it is done, so the time between two is the work between them. A
// pass's barrier out waits for the pass, so passes do not overlap much and the
// split is close to what each costs. Uploads and copies between passes go to
// "between passes".
//
// Inside an instance one more is written where the draws' colour write mask
// goes from none to some or back: a scene's pass is its depth drawn alone and
// then its colour, in one instance, and the two parts are told apart by it.
// The pass's row keeps the whole; the parts are rows of their own after the
// table. (On a tiling chip a timestamp inside an instance says little; on the
// Switch's, which draws in order, it is the work before it.)
#include "renderer_state.h"
#include "gpu_time.h"
#include "../../log.h"

#include <algorithm>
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
        // The part of a pass a mark closes, by its draws: none of them wrote
        // colour, or they did; and whether the pass goes on after the mark.
        constexpr uint8_t kPartNone = 0, kPartDepth = 1, kPartColour = 2, kPartMask = 3, kGoesOn = 4;

        struct Part
        {
            uint64_t ticks = 0, draws = 0, triangles = 0;
        };

        struct Label
        {
            std::string name;
            uint64_t ticks = 0, instances = 0, draws = 0;
            uint64_t lateZ = 0, lateForAlphaTestOff = 0;
            Part parts[2];          // depth alone, colour
            uint64_t changes = 0;   // of the colour write mask inside an instance

            void Clear()
            {
                ticks = instances = draws = lateZ = lateForAlphaTestOff = changes = 0;
                parts[0] = parts[1] = Part{};
            }
        };

        struct Times
        {
            bool on = false;
            std::chrono::steady_clock::time_point from;
            VkQueryPool pool = VK_NULL_HANDLE;
            double nanosecondsPerTick = 1.0;
            uint64_t mask = ~0ull;
            // What each mark of a slot's submission closes, the draws and
            // the triangles made since the mark before, and the part of its
            // pass they were.
            std::vector<uint16_t> labels[kFrameSlots];
            std::vector<uint32_t> draws[kFrameSlots];
            std::vector<uint32_t> triangles[kFrameSlots];
            std::vector<uint8_t> parts[kFrameSlots];
            uint32_t slot = 0;
            uint64_t drawsAtMark = 0;
            uint64_t trianglesDrawn = 0, trianglesAtMark = 0;
            uint8_t part = kPartNone;   // of the pass open, by its draws since the last mark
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
        } t;

        uint16_t LabelFor(const std::string& name)
        {
            const auto [at, added] = t.byName.emplace(name, uint16_t(t.table.size()));
            if (added) t.table.push_back(Label{ name });
            return at->second;
        }

        void Mark(uint16_t label, uint8_t part = kPartNone)
        {
            std::vector<uint16_t>& labels = t.labels[t.slot];
            if (labels.size() >= kMarks) return;
            const VkQueryPool pool = t.pool;
            const uint32_t query = t.slot * kMarks + uint32_t(labels.size());
            labels.push_back(label);
            t.draws[t.slot].push_back(uint32_t(g.draws - t.drawsAtMark));
            t.drawsAtMark = g.draws;
            t.triangles[t.slot].push_back(uint32_t(t.trianglesDrawn - t.trianglesAtMark));
            t.trianglesAtMark = t.trianglesDrawn;
            t.parts[t.slot].push_back(part);
            Record([=](VkCommandBuffer command) {
                vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, query);
            });
        }

        // The slot's last submission is done: its marks are all written.
        void Collect(uint32_t slot)
        {
            std::vector<uint16_t>& labels = t.labels[slot];
            std::vector<uint32_t>& draws = t.draws[slot];
            std::vector<uint32_t>& triangles = t.triangles[slot];
            std::vector<uint8_t>& parts = t.parts[slot];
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
                        if (labels[i] != kBetween && !(parts[i] & kGoesOn)) label.instances++;
                        if (parts[i] & kGoesOn) label.changes++;
                        if (const uint8_t part = parts[i] & kPartMask)
                        {
                            Part& of = label.parts[part - 1];
                            of.ticks += ticks;
                            of.draws += draws[i];
                            of.triangles += triangles[i];
                        }
                    }
                    t.submissions++;
                }
            }
            labels.clear();
            draws.clear();
            triangles.clear();
            parts.clear();
        }

        void PrintPassTimes()
        {
            const uint64_t frames = std::max<uint64_t>(1, g.frames - t.framesAtStart);
            uint64_t all = 0;
            for (const Label& label : t.table) all += label.ticks;
            std::vector<const Label*> order;
            for (const Label& label : t.table) if (label.ticks) order.push_back(&label);
            std::sort(order.begin(), order.end(), [](const Label* a, const Label* b) { return a->ticks > b->ticks; });
            auto ms = [](uint64_t ticks) { return double(ticks) * t.nanosecondsPerTick / 1e6; };
            LOGI("renderer: the GPU's passes over %llu frames (%llu submissions): %.2f ms a frame",
                 (unsigned long long)frames, (unsigned long long)t.submissions, ms(all) / double(frames));
            for (const Label* label : order)
                LOGI("renderer:   %6.2f ms a frame %5.1f%%  %6.1f passes %7.1f draws %6.1f late-Z %6.1f only-alpha-off  %s",
                     ms(label->ticks) / double(frames), 100.0 * double(label->ticks) / double(std::max<uint64_t>(all, 1)),
                     double(label->instances) / double(frames), double(label->draws) / double(frames),
                     double(label->lateZ) / double(frames), double(label->lateForAlphaTestOff) / double(frames),
                     label->name.c_str());
            // The passes whose colour write mask changed inside an instance,
            // by part: what was drawn for depth alone and what with colour.
            bool said = false;
            for (const Label* label : order)
            {
                if (!label->changes) continue;
                if (!said)
                    LOGI("renderer: the passes that draw depth alone and colour in one instance, by part (a timestamp at each "
                         "change of the colour write mask; what comes before a pass's first draw is its first part's):");
                said = true;
                const Part& depth = label->parts[kPartDepth - 1];
                const Part& colour = label->parts[kPartColour - 1];
                LOGI("renderer:   depth alone %6.2f ms a frame %7.1f draws %9.0f triangles | colour %6.2f ms a frame %7.1f draws "
                     "%9.0f triangles | %5.1f changes  %s",
                     ms(depth.ticks) / double(frames), double(depth.draws) / double(frames),
                     double(depth.triangles) / double(frames), ms(colour.ticks) / double(frames),
                     double(colour.draws) / double(frames), double(colour.triangles) / double(frames),
                     double(label->changes) / double(frames), label->name.c_str());
            }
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
        t.on = true;
        LOGI("renderer: timing the GPU's passes from %llu s into the run (MW2_TIME_PASSES)",
             (unsigned long long)seconds);
    }

    void PassTimesBegin(uint32_t slot)
    {
        if (!t.on) return;
        Collect(slot);
        if (!t.counting && std::chrono::steady_clock::now() >= t.from)
        {
            t.counting = true;
            t.framesAtStart = g.frames;
            t.printed = std::chrono::steady_clock::now();
        }
        else if (t.counting && t.every && std::chrono::steady_clock::now() - t.printed >= std::chrono::seconds(t.every))
        {
            PrintPassTimes();
            for (Label& label : t.table) label.Clear();
            t.framesAtStart = g.frames;
            t.submissions = 0;
            t.printed = std::chrono::steady_clock::now();
        }
        t.slot = slot;
        t.open = kBetween;
        t.part = kPartNone;
        t.openedThisFrame.clear();
        const VkQueryPool pool = t.pool;
        Record([=](VkCommandBuffer command) { vkCmdResetQueryPool(command, pool, slot * kMarks, kMarks); });
        Mark(kBetween);
    }

    void PassTimesOpen(const Target& colour, uint32_t samples)
    {
        if (!t.on) return;
        Mark(kBetween);
        char name[96];
        std::snprintf(name, sizeof name, "%ux%u %ux %s", colour.width * colour.scale, colour.height * colour.scale,
                      samples, gpu::ColorTargetFormatName(colour.guestFormat) ?: "?");
        t.open = LabelFor(name);
        t.part = kPartNone;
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
        Mark(t.open, t.part);
        t.open = kBetween;
        t.part = kPartNone;
    }

    void PassTimesBetween()
    {
        if (t.on) Mark(kBetween);
    }

    // Counted when the draw is recorded, which is before its frame's times
    // come back; near enough for a table over many frames. The draw's own
    // command is not queued yet: a mark made here lies before it.
    void PassTimesNoteDraw(bool lateZ, bool lateForAlphaTestOff, bool writesColour, VkPrimitiveTopology topology,
                           uint32_t corners)
    {
        if (!t.on || t.open == kBetween) return;
        // The pass's draws so far were the other part: it ends here.
        const uint8_t part = writesColour ? kPartColour : kPartDepth;
        if (t.part != kPartNone && t.part != part) Mark(t.open, uint8_t(t.part | kGoesOn));
        t.part = part;
        t.trianglesDrawn += TrianglesOf(topology, corners);
        if (!t.counting) return;
        Label& label = t.table[t.open];
        label.lateZ += lateZ;
        label.lateForAlphaTestOff += lateForAlphaTestOff;
    }

    void PassTimesMark(const char* format, ...)
    {
        if (!t.on) return;
        char name[96];
        va_list arguments;
        va_start(arguments, format);
        std::vsnprintf(name, sizeof name, format, arguments);
        va_end(arguments);
        Mark(LabelFor(name));
    }

    // With the device idle.
    void StopPassTimes()
    {
        if (!t.on) return;
        for (uint32_t slot = 0; slot < kFrameSlots; slot++) Collect(slot);
        PrintPassTimes();
        vkDestroyQueryPool(g.device, t.pool, nullptr);
        t.pool = VK_NULL_HANDLE;
        t.on = false;
    }
}

#endif
