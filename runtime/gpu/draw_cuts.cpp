#include "draw_cuts.h"
#include "../env.h"
#include "../log.h"
#include "../report.h"

#include <string_view>

std::atomic<uint32_t> gpu::chip_cuts::g_now{ 0 };

namespace
{
    constexpr uint32_t kAll = gpu::chip_cuts::kDepth | gpu::chip_cuts::kTable | gpu::chip_cuts::kStraight |
                              gpu::chip_cuts::kExchange | gpu::chip_cuts::kParts;
    uint32_t g_chosen = 0;   // what MW2_CHIP_CUTS names; what a turn goes back to
}

void gpu::chip_cuts::Start()
{
    const char* asked = env::Text("MW2_CHIP_CUTS");
    const std::string_view which = asked ? asked : "";
    g_chosen = which == "all" || which == "1" ? kAll
             : which == "depth"               ? kDepth
             : which == "table"               ? kTable
             : which == "straight"            ? kTable | kStraight
             : which == "exchange"            ? kExchange
             : which == "parts"               ? kParts
                                              : 0u;
    if (!which.empty() && which != "0" && !g_chosen)
        LOGW("gpu: MW2_CHIP_CUTS=%s is not one of all, depth, table, straight, exchange, parts, 0: none taken", asked);
    if (!g_chosen && env::Number("MW2_CHIP_CUTS_TURN") && which != "0") g_chosen = kAll;
    g_now.store(g_chosen, std::memory_order_relaxed);
    if (g_chosen)
        LOGI("gpu: MW2_CHIP_CUTS:%s%s%s%s%s", g_chosen & kDepth ? " a depth target is cleared only once drawn into;" : "",
             g_chosen & kTable ? " the frame is copied through the display's colour table in one pass" : "",
             g_chosen & kStraight ? ", straight to the window where it can;" : "",
             g_chosen & kExchange ? " a resolve of a whole surface hands its image over;" : "",
             g_chosen & kParts ? " a smaller scene's copies are kept at its size" : "");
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
