#include "draw_cuts.h"
#include "../env.h"
#include "../log.h"
#include "../report.h"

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
