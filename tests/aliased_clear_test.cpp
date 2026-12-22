// How much of a colour image D3D's Clear of its surface clears
// (runtime/gpu/vulkan/aliased_clear.h), checked on a PC.
//
//   * A rectangle over the whole of the image clears it whole, at 1x, 2x and
//     4x, and one that reaches past it clears no more than the image.
//   * A rectangle that stops short of the image's last pixel, across or down,
//     clears the pixels it covers and no others: before, such a clear was not
//     made at all, and the image kept what the frames before left in it.
//   * A surface of another width in tiles is not this image's, and a rectangle
//     with no samples clears nothing.
//   * The rectangle's edges come from the title in pixels that need not be
//     whole. Half a pixel is a column or a row of samples where a pixel is
//     two of them, and is counted; before, it was cut off first. Whole pixels
//     give what they gave, and a rectangle that does not start at the
//     surface's first sample reaches nothing.
//   * A part is cleared by a rendering instance, so not in legacy mode and
//     not without the device's two commands for one.
#include "gpu/vulkan/aliased_clear.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    bool Is(const vk::aliased::Extent& extent, uint32_t width, uint32_t height)
    {
        return extent.width == width && extent.height == height;
    }
}

int main()
{
    using namespace vk::aliased;

    // 1280 by 720 at 1x: 16 tiles a row.
    Check(TilesPerRow(1280, 0) == 16, "1280 samples a row are 16 tiles");
    Check(TilesPerRow(1281, 0) == 17, "a sample more is a tile more");
    {
        const Extent whole = Cleared(1280, 0, 1280, 720, 16, 1280, 720);
        Check(Is(whole, 1280, 720) && Whole(whole, 1280, 720), "a rectangle over the image clears it whole");
        const Extent past = Cleared(1280, 0, 1280, 720, 16, 1280, 736);
        Check(Is(past, 1280, 720) && Whole(past, 1280, 720), "one that reaches past its rows clears no more than it");
        const Extent part = Cleared(1280, 0, 1280, 720, 16, 1278, 718);
        Check(Is(part, 1278, 718) && !Whole(part, 1280, 720), "one that stops two short clears what it covers");
        const Extent rows = Cleared(1280, 0, 1280, 720, 16, 1280, 360);
        Check(Is(rows, 1280, 360) && !Whole(rows, 1280, 720), "the upper half only is a part");
        const Extent columns = Cleared(1280, 0, 1280, 720, 16, 640, 720);
        Check(Is(columns, 640, 720) && !Whole(columns, 1280, 720), "the left half only is a part");
    }
    // A tall surface, 1040 by 4096 at 13 tiles a row, and a rectangle over a
    // strip at its top: what the last campaign mission clears once a frame.
    Check(TilesPerRow(1040, 0) == 13, "1040 samples a row are 13 tiles");
    {
        const Extent strip = Cleared(1040, 0, 1040, 4096, 13, 960, 256);
        Check(Is(strip, 960, 256) && !Whole(strip, 1040, 4096), "a strip of a tall image is a part");
        const Extent other = Cleared(1040, 0, 1040, 4096, 16, 960, 256);
        Check(!other.width && !other.height, "over a surface of another width it clears none of it");
    }
    // An image narrower than its surface's pitch: 1264 of 1280.
    {
        const Extent whole = Cleared(1280, 0, 1264, 720, 16, 1280, 720);
        Check(Whole(whole, 1264, 720), "a rectangle over the pitch clears an image narrower than it whole");
    }
    // 2x: twice the rows of samples. 640 by 360 pixels are 640 by 720 samples.
    {
        Check(TilesPerRow(640, 1) == 8, "2x does not widen a row");
        const Extent whole = Cleared(640, 1, 640, 360, 8, 640, 720);
        Check(Whole(whole, 640, 360), "2x: all the samples are the whole image");
        const Extent part = Cleared(640, 1, 640, 360, 8, 640, 360);
        Check(Is(part, 640, 180), "2x: half the rows of samples are half the rows of pixels");
    }
    // 4x: twice the columns too. 640 by 360 pixels are 1280 by 720 samples.
    {
        Check(TilesPerRow(640, 2) == 16, "4x widens a row to twice the tiles");
        const Extent whole = Cleared(640, 2, 640, 360, 16, 1280, 720);
        Check(Whole(whole, 640, 360), "4x: all the samples are the whole image");
        const Extent part = Cleared(640, 2, 640, 360, 16, 1276, 716);
        Check(Is(part, 638, 358) && !Whole(part, 640, 360), "4x: four samples short are two pixels short");
    }
    // Not this image's surface, and nothing to clear.
    {
        Check(Is(Cleared(1280, 0, 1280, 720, 8, 640, 720), 0, 0), "a surface of other tiles a row is not the image's");
        Check(Is(Cleared(1280, 0, 1280, 720, 16, 1280, 0), 0, 0), "no rows clear nothing");
        Check(Is(Cleared(1280, 0, 1280, 720, 16, 0, 720), 0, 0), "no columns clear nothing");
        Check(Is(Cleared(640, 2, 640, 360, 16, 1, 720), 0, 0), "4x: one sample across is no pixel");
    }
    // The rectangle as the title's vertices give it, in the surface's pixels.
    const auto reaches = [](const Reach& reach, uint32_t across, uint32_t down) {
        return reach.across == across && reach.down == down;
    };
    // Whole pixels: as many samples as before.
    {
        Check(reaches(Reached(0.0f, 0.0f, 1280.0f, 720.0f, 1280, 0), 1280, 720), "1x: a pixel is a sample");
        Check(reaches(Reached(0.0f, 0.0f, 640.0f, 360.0f, 640, 1), 640, 720), "2x: a pixel is two rows of samples");
        Check(reaches(Reached(0.0f, 0.0f, 640.0f, 360.0f, 640, 2), 1280, 720),
              "4x: a pixel is two rows and two columns");
        Check(reaches(Reached(0.0f, 0.0f, 960.0f, 256.0f, 1040, 0), 960, 256), "the strip of the tall surface");
        Check(reaches(Reached(-0.5f, -0.5f, 640.0f, 360.0f, 640, 2), 1280, 720),
              "one that starts before the first sample starts at it");
    }
    // Half a pixel, where a pixel is two samples that way, is one of them.
    {
        const Reach half = Reached(0.0f, 0.0f, 639.5f, 359.5f, 640, 2);
        Check(reaches(half, 1279, 719), "4x: half a pixel short is one sample short each way, not two");
        // Over the 1280 by 720 image at 1x that lives in the same tiles.
        const Extent part = Cleared(1280, 0, 1280, 720, TilesPerRow(640, 2), half.across, half.down);
        Check(Is(part, 1279, 719) && !Whole(part, 1280, 720), "which is a part one pixel short of that image");
        Check(reaches(Reached(0.0f, 0.0f, 640.0f, 359.5f, 640, 1), 640, 719), "2x: half a pixel down is a row");
    }
    // Part of a sample is none: no more is counted than the rectangle covers.
    {
        Check(reaches(Reached(0.0f, 0.0f, 959.25f, 255.25f, 1040, 0), 959, 255), "1x: a quarter pixel is no sample");
        Check(reaches(Reached(0.0f, 0.0f, 639.25f, 360.0f, 640, 1), 639, 720),
              "2x: a quarter pixel across is no sample");
        Check(reaches(Reached(0.0f, 0.0f, 639.625f, 359.625f, 640, 2), 1279, 719),
              "4x: an eighth past the half is no sample more");
        // Nor is most of one: the count is cut, not rounded to the nearest sample.
        Check(reaches(Reached(0.0f, 0.0f, 959.75f, 255.75f, 1040, 0), 959, 255),
              "1x: three quarters of a pixel are no sample either");
        Check(reaches(Reached(0.0f, 0.0f, 639.875f, 359.875f, 640, 2), 1279, 719),
              "4x: seven eighths of a pixel are one sample, not the pixel");
    }
    // Across, no further than the surface's pitch.
    {
        Check(reaches(Reached(0.0f, 0.0f, 2000.0f, 720.0f, 1280, 0), 1280, 720), "1x: past the pitch is the pitch");
        Check(reaches(Reached(0.0f, 0.0f, 700.0f, 360.0f, 640, 2), 1280, 720), "4x: past the pitch is the pitch");
    }
    // Not a clear from the surface's first sample: nothing is reached.
    {
        Check(reaches(Reached(80.0f, 0.0f, 640.0f, 360.0f, 640, 2), 0, 0), "one that starts a tile in");
        Check(reaches(Reached(0.0f, 16.0f, 640.0f, 360.0f, 640, 2), 0, 0), "one that starts a tile down");
        Check(reaches(Reached(0.0f, 0.0f, 0.0f, 360.0f, 640, 2), 0, 0), "one with no width");
        Check(reaches(Reached(0.0f, 0.0f, 640.0f, 0.0f, 640, 2), 0, 0), "one with no height");
        Check(reaches(Reached(0.0f, 0.0f, 640.0f, 8192.0f, 640, 0), 640, 8192), "8192 rows are the most");
        Check(reaches(Reached(0.0f, 0.0f, 640.0f, 8193.0f, 640, 0), 0, 0), "one taller than that");
    }
    // A part is cleared by a rendering instance.
    {
        Check(PartClearable(false, true, true), "with both commands, out of legacy mode, a part is cleared");
        Check(!PartClearable(true, true, true), "in legacy mode it is not, whatever commands the device has");
        Check(!PartClearable(false, false, true), "nor without the command that begins an instance");
        Check(!PartClearable(false, true, false), "nor without the one that ends it");
    }
    std::printf("aliased clear: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
