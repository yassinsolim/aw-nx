#pragma once
// A decoded XMA frame from the decoder's planar floats to the title's interleaved 16-bit big-endian PCM,
// saturated: what apu/xma.cpp's ConvertFrame does 860 times a second in a match, on the sound's thread.
//
// Portable is the loop as it always was. Neon is the same arithmetic eight samples at a time, for the Switch:
// the same clamp (a compare and a select each side, so a NaN stays one and converts to 0 as the scalar
// conversion does), the same multiply, the same truncating conversion. tests/xma_convert_test.cpp holds the
// two against each other on an aarch64 machine, and Portable against known values everywhere.
#include <algorithm>
#include <cstdint>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace apu::xma_convert
{
    constexpr uint32_t kSamples = 512;   // a frame's samples, a channel
    // Whether Frame is Neon here.
#if defined(__aarch64__)
    constexpr bool kEightAtATime = true;
#else
    constexpr bool kEightAtATime = false;
#endif

    // `right` is null for one channel; `stereo` is whether the title's buffer has two (a single channel is then
    // written to both). `out` takes kSamples a channel of the title's.
    inline void Portable(const float* left, const float* right, bool stereo, int16_t* out)
    {
        constexpr float scale = float((1 << 15) - 1);
        const float* in[2] = { left, right };
        const uint32_t channels = right ? 2 : 1;
        uint32_t o = 0;
        for (uint32_t i = 0; i < kSamples; i++)
        {
            for (uint32_t c = 0; c < channels; c++)
            {
                const float v = std::clamp(in[c][i], -1.0f, 1.0f) * scale;
                const int16_t s = int16_t(v);
                out[o++] = int16_t(__builtin_bswap16(uint16_t(s)));
            }
            if (stereo && channels == 1)
            {
                out[o] = out[o - 1];
                o++;
            }
        }
    }

#if defined(__aarch64__)
    namespace detail
    {
        // Eight samples: clamped as std::clamp clamps, scaled, truncated, narrowed, byte-swapped.
        inline int16x8_t Eight(const float* in)
        {
            const float32x4_t low = vdupq_n_f32(-1.0f), high = vdupq_n_f32(1.0f), scale = vdupq_n_f32(32767.0f);
            const auto four = [&](float32x4_t v) {
                v = vbslq_f32(vcltq_f32(v, low), low, vbslq_f32(vcltq_f32(high, v), high, v));
                return vmovn_s32(vcvtq_s32_f32(vmulq_f32(v, scale)));
            };
            const int16x8_t host = vcombine_s16(four(vld1q_f32(in)), four(vld1q_f32(in + 4)));
            return vreinterpretq_s16_u8(vrev16q_u8(vreinterpretq_u8_s16(host)));
        }
    }

    inline void Neon(const float* left, const float* right, bool stereo, int16_t* out)
    {
        static_assert(kSamples % 8 == 0);
        for (uint32_t i = 0; i < kSamples; i += 8)
        {
            const int16x8_t l = detail::Eight(left + i);
            if (right)
            {
                vst2q_s16(out + 2 * i, int16x8x2_t{ { l, detail::Eight(right + i) } });
            }
            else if (stereo)
            {
                vst2q_s16(out + 2 * i, int16x8x2_t{ { l, l } });
            }
            else
            {
                vst1q_s16(out + i, l);
            }
        }
    }
#endif

    inline void Frame(const float* left, const float* right, bool stereo, int16_t* out)
    {
#if defined(__aarch64__)
        Neon(left, right, stereo, out);
#else
        Portable(left, right, stereo, out);
#endif
    }
}
