// The XMA frame's conversion to the title's PCM (runtime/apu/xma_convert.h): Portable against known values on
// every machine, and Neon against Portable, bit for bit, where the machine is aarch64.
#include "apu/xma_convert.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

using namespace apu::xma_convert;

namespace
{
    int g_failed = 0;

    void Check(bool ok, const char* what)
    {
        if (ok) return;
        std::printf("FAILED: %s\n", what);
        g_failed++;
    }

    int16_t Host(int16_t big) { return int16_t(__builtin_bswap16(uint16_t(big))); }

#if defined(__aarch64__)
    // The values a decoder can hand over and a few it should not: the ends, both zeros, the steps around a
    // whole count, the smallest numbers, infinities and NaNs.
    std::vector<float> Specials()
    {
        std::vector<float> v = { 0.0f, -0.0f, 1.0f, -1.0f, 1.0000001f, -1.0000001f, 0.99999994f, -0.99999994f,
                                 2.0f, -2.0f, 1e30f, -1e30f, 0.5f, -0.5f, 1.0f / 32767.0f, -1.0f / 32767.0f,
                                 std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
                                 std::numeric_limits<float>::quiet_NaN(), -std::numeric_limits<float>::quiet_NaN(),
                                 std::numeric_limits<float>::denorm_min(), -std::numeric_limits<float>::denorm_min(),
                                 std::numeric_limits<float>::min(), std::numeric_limits<float>::epsilon() };
        for (int count = -32767; count <= 32767; count += 4681)
            for (const float nudge : { -1e-7f, 0.0f, 1e-7f })
                v.push_back(float(count) / 32767.0f + nudge);
        return v;
    }
#endif
}

int main()
{
    // Portable, by hand.
    {
        std::vector<float> left(kSamples, 0.0f), right(kSamples, 0.0f);
        left[0] = 1.0f; left[1] = -1.0f; left[2] = 0.5f; left[3] = 3.0f; left[4] = -3.0f;
        left[5] = std::numeric_limits<float>::quiet_NaN(); left[6] = 0.99999f; left[7] = -0.25f;
        right[0] = -1.0f; right[1] = 0.25f;
        std::vector<int16_t> out(2 * kSamples, 0x5555);
        Portable(left.data(), right.data(), true, out.data());
        Check(Host(out[0]) == 32767 && Host(out[1]) == -32767, "full scale is 32767, either sign, left then right");
        Check(Host(out[2]) == -32767 && Host(out[3]) == 8191, "the second sample of each channel (0.25 * 32767 = 8191.75 truncates)");
        Check(Host(out[4]) == 16383, "a half truncates to 16383");
        Check(Host(out[6]) == 32767 && Host(out[8]) == -32767, "a value outside is the end it is nearer");
        Check(Host(out[10]) == 0, "a NaN is silence");
        Check(Host(out[12]) == 32766 && Host(out[14]) == -8191, "truncation is towards zero");
        std::vector<int16_t> mono(kSamples, 0x5555), twice(2 * kSamples, 0x5555);
        Portable(left.data(), nullptr, false, mono.data());
        Portable(left.data(), nullptr, true, twice.data());
        bool same = true;
        for (uint32_t i = 0; i < kSamples; i++)
            same = same && mono[i] == out[2 * i] && twice[2 * i] == mono[i] && twice[2 * i + 1] == mono[i];
        Check(same, "one channel alone is the left of two, and fills both of a stereo buffer");
    }

#if defined(__aarch64__)
    // Neon against Portable: the specials in every lane, then random frames.
    {
        const std::vector<float> specials = Specials();
        std::mt19937 random(20261204);
        std::uniform_real_distribution<float> wide(-1.6f, 1.6f), narrow(-1.0f, 1.0f);
        std::vector<float> left(kSamples), right(kSamples);
        std::vector<int16_t> a(2 * kSamples), b(2 * kSamples);
        uint64_t frames = 0, different = 0;
        const auto both = [&](const float* r, bool stereo) {
            std::fill(a.begin(), a.end(), int16_t(0x1111));
            std::fill(b.begin(), b.end(), int16_t(0x1111));
            Portable(left.data(), r, stereo, a.data());
            Neon(left.data(), r, stereo, b.data());
            frames++;
            if (std::memcmp(a.data(), b.data(), a.size() * sizeof(int16_t))) different++;
        };
        for (uint32_t shift = 0; shift < 8; shift++)
        {
            for (uint32_t i = 0; i < kSamples; i++)
            {
                left[i] = specials[(i + shift) % specials.size()];
                right[i] = specials[(i * 7 + shift) % specials.size()];
            }
            both(right.data(), true);
            both(nullptr, true);
            both(nullptr, false);
        }
        for (uint32_t round = 0; round < 20000; round++)
        {
            for (uint32_t i = 0; i < kSamples; i++)
            {
                left[i] = (round & 1) ? wide(random) : narrow(random);
                right[i] = (round & 2) ? wide(random) : narrow(random);
            }
            both(right.data(), true);
            both(nullptr, true);
            both(nullptr, false);
        }
        std::printf("Neon against Portable: %llu frames, %llu different\n", (unsigned long long)frames,
                    (unsigned long long)different);
        Check(different == 0, "Neon writes what Portable writes");
    }
#else
    std::printf("not an aarch64 machine: Neon is not built here\n");
#endif

    if (g_failed) return 1;
    std::printf("xma_convert: ok\n");
    return 0;
}
