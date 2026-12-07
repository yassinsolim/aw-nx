#include "draw_cuts.h"
#include "../env.h"
#include "../log.h"
#include "../report.h"

#include <string_view>

std::atomic<bool> gpu::cuts::g_on{ true };

void gpu::cuts::Start()
{
    const bool on = !env::Text("MW2_DRAW_CUTS") || env::Flag("MW2_DRAW_CUTS");
    g_on.store(on, std::memory_order_relaxed);
    if (!on) LOGI("gpu: MW2_DRAW_CUTS=0: the ring consumer's tables, lookups and walks as before December 2026");
}

void gpu::cuts::Frame(bool world)
{
    static const unsigned turn = unsigned(env::Number("MW2_DRAW_CUTS_TURN"));
    if (!turn || !world) return;
    static unsigned frames = 0;
    static bool said = false;
    if (!said)
    {
        said = true;
        report::Variant(On() ? "draw cuts on" : "draw cuts off");
    }
    if (++frames < turn) return;
    frames = 0;
    const bool on = !On();
    g_on.store(on, std::memory_order_relaxed);
    report::Variant(on ? "draw cuts on" : "draw cuts off");
}

std::atomic<uint32_t> gpu::chip_cuts::g_now{ 0 };

namespace
{
    uint32_t g_chosen = 0;   // what MW2_CHIP_CUTS names; what a turn goes back to
}

void gpu::chip_cuts::Start()
{
    const char* asked = env::Text("MW2_CHIP_CUTS");
    const std::string_view which = asked ? asked : "";
    g_chosen = which == "all" || which == "1" ? kDepth | kTable
             : which == "depth"               ? kDepth
             : which == "table"               ? kTable
                                              : 0u;
    if (!which.empty() && which != "0" && !g_chosen)
        LOGW("gpu: MW2_CHIP_CUTS=%s is not one of all, depth, table, 0: none taken", asked);
    if (!g_chosen && env::Number("MW2_CHIP_CUTS_TURN") && which != "0") g_chosen = kDepth | kTable;
    g_now.store(g_chosen, std::memory_order_relaxed);
    if (g_chosen)
        LOGI("gpu: MW2_CHIP_CUTS:%s%s", g_chosen & kDepth ? " a depth target is cleared only once drawn into;" : "",
             g_chosen & kTable ? " the frame is copied through the display's colour table in one pass" : "");
}

void gpu::chip_cuts::Frame(bool world)
{
    static const unsigned turn = unsigned(env::Number("MW2_CHIP_CUTS_TURN"));
    if (!turn || !world || !g_chosen) return;
    static unsigned frames = 0;
    static bool said = false;
    if (!said)
    {
        said = true;
        report::Variant(g_now.load(std::memory_order_relaxed) ? "chip cuts on" : "chip cuts off");
    }
    if (++frames < turn) return;
    frames = 0;
    const uint32_t now = g_now.load(std::memory_order_relaxed) ? 0u : g_chosen;
    g_now.store(now, std::memory_order_relaxed);
    report::Variant(now ? "chip cuts on" : "chip cuts off");
}
