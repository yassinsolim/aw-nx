#pragma once
// MW2_DEPTH_PREPASS (d3d_hooks.cpp): which opaque surfaces Advanced Warfare
// draws for their depth alone before it draws them in colour, its engine's
// r_depthPrepass.
#include <atomic>
#include <cstdint>
#include <cstring>

namespace depth_prepass
{
    // The engine's own three, in its order; kUnread is a text that is none.
    enum Mode : int { kNone, kNear, kAll, kUnread = -1 };

    inline Mode ModeOf(const char* text)
    {
        if (!text) return kNear;   // the title's own default
        if (!std::strcmp(text, "none")) return kNone;
        if (!std::strcmp(text, "near")) return kNear;
        if (!std::strcmp(text, "all")) return kAll;
        return kUnread;
    }

    inline const char* CommandOf(Mode mode)
    {
        return mode == kNone ? "r_depthPrepass None" : mode == kAll ? "r_depthPrepass All" : "r_depthPrepass Near";
    }

    // MW2_PLAY_TURN's `prepass` arm: the title's own for as long as the turn
    // lasts, whatever the switch says. Written by the ring consumer, read at
    // the title's present.
    inline std::atomic<bool> g_titlesTurn{ false };
}
