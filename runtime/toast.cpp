// The achievement popup's queue and its fade (toast.h). The picture is drawn
// elsewhere: toast_compose.cpp on the desktop, the app on Android.
#include "toast.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>

namespace
{
    std::mutex g_lock;
    std::deque<toast::Picture> g_waiting;

    // The presenter's own: the popup up now.
    toast::Picture g_current;
    bool g_up = false;
    uint64_t g_serial = 0;
    std::chrono::steady_clock::time_point g_since{};

    std::atomic<uint32_t> g_windowHeight{ 0 };
}

void toast::Show(Picture picture)
{
    if (!picture.width || !picture.height || picture.pixels.size() != size_t(picture.width) * picture.height * 4)
        return;
    std::lock_guard guard(g_lock);
    g_waiting.push_back(std::move(picture));
}

toast::Shown toast::Now(std::chrono::steady_clock::time_point now)
{
    if (g_up && now - g_since >= kFadeIn + kHold + kFadeOut) g_up = false;
    if (!g_up)
    {
        std::lock_guard guard(g_lock);
        if (g_waiting.empty()) return {};
        g_current = std::move(g_waiting.front());
        g_waiting.pop_front();
        g_up = true;
        g_serial++;
        g_since = now;
    }
    using Seconds = std::chrono::duration<float>;
    const auto in = now - g_since;
    float opacity = 1;
    if (in < kFadeIn) opacity = Seconds(in).count() / Seconds(kFadeIn).count();
    else if (in > kFadeIn + kHold) opacity = 1 - Seconds(in - kFadeIn - kHold).count() / Seconds(kFadeOut).count();
    return { &g_current, g_serial, std::clamp(opacity, 0.0f, 1.0f) };
}

void toast::SetWindowHeight(uint32_t height) { g_windowHeight.store(height, std::memory_order_relaxed); }
uint32_t toast::WindowHeight() { return g_windowHeight.load(std::memory_order_relaxed); }

uint32_t toast::HeightFor(uint32_t windowHeight)
{
    // Before the window says (or with none), the size for 1080 lines.
    const uint32_t lines = windowHeight ? windowHeight : 1080;
    return std::clamp(lines / 12, 48u, 180u);
}
