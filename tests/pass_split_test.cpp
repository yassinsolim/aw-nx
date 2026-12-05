// MW2_TIME_PASSES's split of a pass at its colour write mask
// (runtime/gpu/vulkan/renderer_passtime.cpp), compiled here as the game
// compiles it, over a graphics chip that is a clock: a draw takes so many
// ticks, and a timestamp is the clock where it is written.
//
// A scene's pass is one rendering instance: its depth drawn alone, then its
// colour. The pass's row says the two together (26 to 27 ms of the Switch's
// chip in the campaign, 5 Dec 2026), so a timestamp is written where the
// draws' colour write mask goes from none to some, or back, and the parts are
// rows of their own. Checked here:
//   * with the key unset nothing is asked of the driver and nothing is said,
//     whatever is drawn;
//   * with it, a frame's timestamps are the ones it had -- one at its start,
//     two a pass, one at its end -- and one more for each change of the mask;
//   * the pass's own row is what it was (the whole, one pass a frame);
//   * the parts' rows have each part's time, draws and triangles, for the pass
//     that has both and for no other.
#include "gpu/vulkan/renderer_state.h"
#include "gpu/vulkan/gpu_time.h"
#include "gpu/vulkan/recorder.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace vk::renderer::detail;

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stdout, "FAIL: %s\n", what.c_str());
    }

    void Set(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value) setenv(name, value, 1);
        else unsetenv(name);
#endif
    }

    std::vector<std::string> Lines(const std::string& path)
    {
        std::ifstream in(path);
        std::vector<std::string> lines;
        for (std::string line; std::getline(in, line);)
            if (!line.empty()) lines.push_back(line);
        return lines;
    }

    // ---- the chip: a clock, and the timestamps written from it ---------------
    uint64_t g_clock = 0;
    uint64_t g_stamps[kFrameSlots * 4096] = {};
    uint64_t g_timestamps = 0, g_resets = 0, g_driverCalls = 0;

    // One draw of the pass open, as renderer_draw.cpp makes it: the timer is
    // told before the draw's command is queued, then the chip works.
    void Draw(bool writesColour, VkPrimitiveTopology topology, uint32_t corners, uint64_t ticks)
    {
        PassTimesNoteDraw(false, false, writesColour, topology, corners);
        g_clock += ticks;
        g.draws++;
    }

    Target Surface(uint32_t width, uint32_t height)
    {
        Target target;
        target.width = width;
        target.height = height;
        return target;
    }

    constexpr VkPrimitiveTopology kList = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, kStrip = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

    // A frame of three passes: a shadow map (depth alone throughout), the
    // scene (depth alone, colour, and a little depth alone again) and the HUD
    // (colour throughout). 5 x 2 + (10 x 3 + 20 x 5 + 2 x 3) + 4 x 1 ticks.
    void Frame(uint32_t slot)
    {
        PassTimesBegin(slot);
        PassTimesOpen(Surface(512, 512), 1);
        for (int i = 0; i < 5; i++) Draw(false, kList, 300, 2);
        PassTimesClose();
        PassTimesOpen(Surface(1024, 600), 1);
        for (int i = 0; i < 10; i++) Draw(false, kList, 300, 3);    // 100 triangles each
        for (int i = 0; i < 20; i++) Draw(true, kStrip, 52, 5);     // 50 triangles each
        for (int i = 0; i < 2; i++) Draw(false, kList, 300, 3);
        PassTimesClose();
        PassTimesOpen(Surface(1280, 720), 1);
        for (int i = 0; i < 4; i++) Draw(true, kList, 6, 1);
        PassTimesClose();
        PassTimesBetween();
        g.frames++;
    }
}

// ---- what renderer_passtime.cpp asks of the rest of the renderer ------------
namespace vk::renderer::detail
{
    State g;
}
uint32_t vk::pipeline::QueueFamily() { return 0; }
// A tick of this chip is a millisecond.
double vk::gpu_time::NanosecondsPerTick(const VkPhysicalDeviceLimits&) { return 1e6; }
// The recorder, not threaded: a command runs where it is queued.
bool vk::record::detail::threaded = false;
VkCommandBuffer vk::record::detail::into = VK_NULL_HANDLE;
void (*vk::record::detail::settle)() = nullptr;
void (*vk::record::detail::release)() = nullptr;
void* vk::record::detail::Reserve(uint32_t) { return nullptr; }
void vk::record::detail::Publish(bool) {}

// ---- the driver --------------------------------------------------------------
extern "C" {
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t* count,
                                                                    VkQueueFamilyProperties* properties)
{
    g_driverCalls++;
    *count = 1;
    if (properties)
    {
        properties[0] = {};
        properties[0].timestampValidBits = 64;
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties* properties)
{
    g_driverCalls++;
    *properties = {};
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo*, const VkAllocationCallbacks*,
                                                 VkQueryPool* pool)
{
    g_driverCalls++;
    *pool = VkQueryPool(uintptr_t(1));
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice, VkQueryPool, const VkAllocationCallbacks*) { g_driverCalls++; }
VKAPI_ATTR void VKAPI_CALL vkCmdResetQueryPool(VkCommandBuffer, VkQueryPool, uint32_t, uint32_t)
{
    g_driverCalls++;
    g_resets++;
}
VKAPI_ATTR void VKAPI_CALL vkCmdWriteTimestamp(VkCommandBuffer, VkPipelineStageFlagBits, VkQueryPool, uint32_t query)
{
    g_driverCalls++;
    g_timestamps++;
    g_stamps[query] = g_clock;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice, VkQueryPool, uint32_t first, uint32_t count, size_t, void* data,
                                                     VkDeviceSize, VkQueryResultFlags)
{
    g_driverCalls++;
    for (uint32_t i = 0; i < count; i++) static_cast<uint64_t*>(data)[i] = g_stamps[first + i];
    return VK_SUCCESS;
}
}

int main()
{
    for (const char* name : { "MW2_TIME_PASSES", "MW2_TIME_PASSES_EVERY", "MW2_TIME_PASSES_EACH", "MW2_TIME_PASSES_ORDER",
                              "MW2_LOG_TIME" })
        Set(name, nullptr);

    // The runtime's lines to a file, as warmup_list_test.cpp takes them.
    const std::string log = (std::filesystem::temp_directory_path() / "pass-split-test.log").string();
    if (!std::freopen(log.c_str(), "w", stderr))
    {
        std::fprintf(stdout, "cannot write %s\n", log.c_str());
        return 2;
    }
    std::setvbuf(stderr, nullptr, _IONBF, 0);

    // ---- the key unset: the same frames, and nothing ------------------------
    StartPassTimes();
    for (uint32_t frame = 0; frame < 6; frame++) Frame(frame % kFrameSlots);
    StopPassTimes();
    Check(g_driverCalls == 0, "with MW2_TIME_PASSES unset nothing is asked of the driver (" + std::to_string(g_driverCalls) +
                                  " calls in 6 frames)");
    Check(Lines(log).empty(), "and nothing is said (" + std::to_string(Lines(log).size()) + " lines)");

    // ---- the key set ---------------------------------------------------------
    constexpr uint32_t kFrames = 30;
    Set("MW2_TIME_PASSES", "0");
    Set("MW2_TIME_PASSES_EACH", "1");
    g_clock = 0;
    StartPassTimes();
    for (uint32_t frame = 0; frame < kFrames; frame++) Frame(frame % kFrameSlots);
    // A frame's timestamps as they were -- its start, two a pass, its end --
    // and the scene's two changes of the mask.
    Check(g_timestamps == kFrames * (1 + 3 * 2 + 1 + 2), "a frame has the 8 timestamps it had and one for each change of the mask (" +
                                                             std::to_string(g_timestamps) + " in " + std::to_string(kFrames) + " frames)");
    Check(g_resets == kFrames, "the slot's queries are reset once a frame (" + std::to_string(g_resets) + ")");
    StopPassTimes();

    const std::vector<std::string> lines = Lines(log);
    // The table's rows: the scene's is the whole pass, once a frame.
    bool sceneRow = false, shadowRow = false;
    for (const std::string& line : lines)
    {
        if (line.find("depth alone") != std::string::npos || line.find(" passes ") == std::string::npos) continue;
        double ms = 0, share = 0, passes = 0, draws = 0;
        if (std::sscanf(line.c_str() + line.find("renderer:") + 9, "%lf ms a frame %lf%% %lf passes %lf draws", &ms, &share, &passes,
                        &draws) != 4)
            continue;
        if (line.find("1024x600 1x") != std::string::npos)
        {
            sceneRow = true;
            Check(ms == 136.0 && passes == 1.0 && draws == 32.0, "the scene's own row is the whole pass, one a frame: " + line);
        }
        if (line.find("512x512 1x") != std::string::npos)
        {
            shadowRow = true;
            Check(ms == 10.0 && passes == 1.0 && draws == 5.0, "a pass of depth alone throughout is one row as before: " + line);
        }
    }
    Check(sceneRow && shadowRow, "the table has the scene's row and the shadow map's");

    // The parts' rows: the scene's, and no other pass's.
    size_t parts = 0;
    for (const std::string& line : lines)
    {
        const size_t at = line.find("depth alone ");
        if (at == std::string::npos || line.find("by part") != std::string::npos) continue;
        parts++;
        double depthMs = 0, depthDraws = 0, depthTriangles = 0, colourMs = 0, colourDraws = 0, colourTriangles = 0, changes = 0;
        const int read = std::sscanf(line.c_str() + at,
                                     "depth alone %lf ms a frame %lf draws %lf triangles | colour %lf ms a frame %lf draws %lf "
                                     "triangles | %lf changes",
                                     &depthMs, &depthDraws, &depthTriangles, &colourMs, &colourDraws, &colourTriangles, &changes);
        Check(read == 7 && line.find("1024x600 1x") != std::string::npos, "the parts' row is the scene's: " + line);
        Check(depthMs == 36.0 && depthDraws == 12.0 && depthTriangles == 1200.0,
              "depth alone: 36 ms, 12 draws, 1,200 triangles a frame: " + line);
        Check(colourMs == 100.0 && colourDraws == 20.0 && colourTriangles == 1000.0,
              "colour: 100 ms, 20 draws, 1,000 triangles a frame: " + line);
        Check(changes == 2.0, "two changes of the mask a frame, none to some and back: " + line);
    }
    Check(parts == 1, "one pass has both parts, and one row says them (" + std::to_string(parts) + ")");

    std::fprintf(stdout, "pass-split: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
