#pragma once
// The display's colour table as arithmetic (window_table.h). A title's table
// is a smooth curve, its brightness setting, and a polynomial of the square
// root is a sum of five terms where a table is an indexed read a channel a
// pixel, which is most of what the window's pass costs a GM20B. Fitted on the
// processor when the table changes; a table that is no such curve is looked
// up as it was.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vk::colour_curve
{
    constexpr uint32_t kTerms = 5;

    struct Curve
    {
        // out = c[0] + s * (c[1] + s * (...)), s the square root of the
        // channel, both 0 to 1.
        float channels[3][kTerms];
    };

    // A channel of a table's entry (ten bits: red from bit 20, green from 10,
    // blue from 0), and the eight-bit step the lookup writes for it.
    inline uint32_t Ten(uint32_t entry, uint32_t channel) { return entry >> (20 - 10 * channel) & 0x3FF; }
    inline uint32_t Step(uint32_t ten) { return (ten * 255 + 511) / 1023; }

    inline float At(const float (&c)[kTerms], float value)
    {
        const float s = std::sqrt(value);
        return c[0] + s * (c[1] + s * (c[2] + s * (c[3] + s * c[4])));
    }

    // How far the curve may be from the table's own ten-bit value, in
    // eight-bit steps: under one half, what is written is the lookup's step or
    // the one beside it.
    constexpr double kFurthest = 0.45;

    // Least squares over the 256 entries, weighted again and again by what is
    // still off (Lawson), which goes to the least greatest error.
    inline bool FitChannel(const uint32_t* table, uint32_t channel, float (&out)[kTerms])
    {
        constexpr uint32_t kEntries = 256;
        double s[kEntries], wanted[kEntries], weight[kEntries];
        for (uint32_t i = 0; i < kEntries; i++)
        {
            s[i] = std::sqrt(i / 255.0);
            wanted[i] = Ten(table[i], channel) / 1023.0;
            weight[i] = 1.0 / kEntries;
        }
        double best = 1.0;
        for (uint32_t turn = 0; turn < 60; turn++)
        {
            double m[kTerms][kTerms + 1]{};
            for (uint32_t i = 0; i < kEntries; i++)
            {
                double power[kTerms];
                for (uint32_t k = 0; k < kTerms; k++) power[k] = k ? power[k - 1] * s[i] : 1.0;
                for (uint32_t r = 0; r < kTerms; r++)
                {
                    for (uint32_t k = 0; k < kTerms; k++) m[r][k] += weight[i] * power[r] * power[k];
                    m[r][kTerms] += weight[i] * power[r] * wanted[i];
                }
            }
            for (uint32_t k = 0; k < kTerms; k++)
            {
                uint32_t pivot = k;
                for (uint32_t r = k + 1; r < kTerms; r++)
                    if (std::fabs(m[r][k]) > std::fabs(m[pivot][k])) pivot = r;
                if (std::fabs(m[pivot][k]) < 1e-14) return false;
                std::swap(m[k], m[pivot]);
                for (uint32_t r = 0; r < kTerms; r++)
                {
                    if (r == k) continue;
                    const double by = m[r][k] / m[k][k];
                    for (uint32_t to = k; to <= kTerms; to++) m[r][to] -= by * m[k][to];
                }
            }
            float c[kTerms];
            for (uint32_t k = 0; k < kTerms; k++) c[k] = float(m[k][kTerms] / m[k][k]);
            double furthest = 0.0, sum = 0.0;
            for (uint32_t i = 0; i < kEntries; i++)
            {
                const double off = std::fabs(At(c, i / 255.0f) - wanted[i]);
                furthest = std::max(furthest, off);
                weight[i] *= off + 1e-9;
                sum += weight[i];
            }
            for (double& w : weight) w /= sum;
            if (furthest < best)
            {
                best = furthest;
                std::copy(c, c + kTerms, out);
            }
        }
        return best * 255.0 <= kFurthest;
    }

    // `table`: gpu::DisplayColourTable's 256 entries. False: look it up.
    inline bool Fit(const uint32_t* table, Curve& curve)
    {
        for (uint32_t channel = 0; channel < 3; channel++)
            if (!FitChannel(table, channel, curve.channels[channel])) return false;
        return true;
    }
}
