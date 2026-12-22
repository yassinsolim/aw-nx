// D3D's Clear of a colour surface, as the depth-only rectangle the title's
// library draws over the surface's tiles (ClearAliasedColour,
// renderer_targets.cpp), with no device: how much of a colour image that
// lives in those tiles the rectangle clears.
//
// The rectangle is from the surface's first sample, so many samples across
// and down. A colour image is the surface's when it has as many tiles a row;
// it is cleared whole where the rectangle reaches its last pixel, and
// otherwise over the pixels the rectangle's samples are. A surface that is not
// a whole number of tiles is cleared so.
#pragma once

#include <algorithm>
#include <cstdint>

namespace vk::aliased
{
    // A surface's samples, as its register says them: 0 is 1x, 1 is 2x, which
    // doubles the rows, and 2 is 4x, which doubles the columns too.
    constexpr uint32_t Wide(uint32_t samples) { return samples == 2 ? 1 : 0; }
    constexpr uint32_t Tall(uint32_t samples) { return samples ? 1 : 0; }

    // A tile is 80 samples by 16.
    constexpr uint32_t TilesPerRow(uint32_t pitch, uint32_t samples)
    {
        return ((pitch << Wide(samples)) + 79) / 80;
    }

    struct Extent
    {
        uint32_t width = 0, height = 0;  // in the image's pixels; none when either is 0
    };

    // What a rectangle `across` samples by `down`, over a surface of
    // `tilesPerRow` tiles a row, clears of an image `width` by `height` pixels
    // whose surface has `pitch` pixels a row at `samples`.
    constexpr Extent Cleared(uint32_t pitch, uint32_t samples, uint32_t width, uint32_t height,
                             uint32_t tilesPerRow, uint32_t across, uint32_t down)
    {
        if (TilesPerRow(pitch, samples) != tilesPerRow) return {};
        const Extent extent{ std::min(width, across >> Wide(samples)), std::min(height, down >> Tall(samples)) };
        return extent.width && extent.height ? extent : Extent{};
    }

    constexpr bool Whole(const Extent& extent, uint32_t width, uint32_t height)
    {
        return extent.width == width && extent.height == height;
    }

    // How far a rectangle reaches from the surface's first sample: so many
    // samples across and so many down. None when either is 0.
    struct Reach
    {
        uint32_t across = 0, down = 0;
    };

    // The reach of the rectangle the title's vertices give: `left`, `top`,
    // `right` and `bottom` in the pixels of a surface `pitch` pixels a row at
    // `samples`. One that does not start at the surface's first sample, or is
    // empty, or is taller than 8192 rows, reaches nothing and is not acted on.
    //
    // An edge need not be a whole pixel. A pixel is two columns of samples at
    // 4x and two rows at 2x and 4x, so the samples are counted from the edge
    // itself: 639.5 pixels across at 4x are 1279 columns. (Cut down to whole
    // pixels first, as it was before, they were 1278: a column the rectangle
    // covers was left out.) Part of a sample is none, so no more is counted
    // than the rectangle covers, and across it is not past the pitch.
    //
    // This is the least such an edge can mean. Where the title has its pixels'
    // centres on whole numbers, an edge at 639.5 is the end of the 640th pixel
    // and means 1280 columns; the register that says so is not read by this
    // renderer and the edges the title sends have not been logged, so that
    // half pixel is not added here.
    constexpr Reach Reached(float left, float top, float right, float bottom, uint32_t pitch, uint32_t samples)
    {
        if (!(left <= 0.0f && top <= 0.0f && right > 0.0f && bottom > 0.0f && bottom <= 8192.0f)) return {};
        return { uint32_t(std::min(right, float(pitch)) * float(1u << Wide(samples))),
                 uint32_t(bottom * float(1u << Tall(samples))) };
    }

    // Whether a part of an image can be cleared at all. It is cleared by a
    // rendering instance of its own (ClearColourPart), and a run in legacy
    // mode draws with render passes and records none, whatever commands the
    // device has (DepthClearsInPass, the same rule); nor is one recorded
    // without both commands. A part that cannot be cleared is left, as all
    // parts were before they were cleared.
    constexpr bool PartClearable(bool legacyMode, bool beginRendering, bool endRendering)
    {
        return !legacyMode && beginRendering && endRendering;
    }
}
