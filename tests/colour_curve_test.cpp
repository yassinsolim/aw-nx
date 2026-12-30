// The display's colour table as a curve (runtime/gpu/vulkan/colour_curve.h):
// what is written for each of a channel's 256 values against the lookup.
#include "gpu/vulkan/colour_curve.h"

#include <cstdio>
#include <cstdlib>

static int g_failures = 0;

static void Expect(bool good, const char* what, double of)
{
    if (good) return;
    std::printf("FAIL: %s (%g)\n", what, of);
    ++g_failures;
}

int main()
{
    using namespace vk::colour_curve;
    // Brightness ramps from darker to brighter, a channel each its own.
    uint32_t table[256];
    for (const double power : { 0.55, 0.7, 0.8, 1.0, 1.25, 1.6 })
    {
        const double powers[3] = { power, power * 1.05, 1.0 };
        for (uint32_t i = 0; i < 256; i++)
        {
            table[i] = 0;
            for (uint32_t c = 0; c < 3; c++)
                table[i] |= uint32_t(std::lround(1023.0 * std::pow(i / 255.0, powers[c]))) << (20 - 10 * c);
        }
        Curve curve;
        if (!Fit(table, curve)) { Expect(false, "a brightness ramp is a curve", power); continue; }
        int apart = 0, others = 0;
        for (uint32_t c = 0; c < 3; c++)
            for (uint32_t i = 0; i < 256; i++)
            {
                const float value = std::fmin(std::fmax(At(curve.channels[c], i / 255.0f), 0.0f), 1.0f);
                const int off = std::abs(int(value * 255.0f + 0.5f) - int(Step(Ten(table[i], c))));
                apart = std::max(apart, off);
                others += off != 0;
            }
        Expect(apart <= 1, "a step beside the lookup's at most", apart);
        Expect(others < 768 / 5, "most values are the lookup's own", others);
    }
    // One with a corner in it, and one that turns the picture over in steps.
    for (uint32_t i = 0; i < 256; i++) table[i] = (i < 128 ? 0 : (i - 128) * 8) * 0x100401u;
    Curve curve;
    Expect(!Fit(table, curve), "a corner is looked up", 0);
    for (uint32_t i = 0; i < 256; i++) table[i] = (i / 32 * 128) * 0x100401u;
    Expect(!Fit(table, curve), "steps are looked up", 0);
    return g_failures ? 1 : 0;
}
