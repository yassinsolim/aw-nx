#pragma once
// The finished frame drawn straight into the window's image through the
// display's colour table (MW2_CHIP_CUTS=straight, gpu/draw_cuts.h). The
// other way there is two copies of the whole picture: the table's pass from
// the frame to the presented image (display_table.h), and the window's from
// that to its own.
//
// Only where the window is the frame's size, so that a pixel is a texel. The
// shaders are shaders/sharpen.vert and window_table.frag, compiled by
// tools/gen_sharpen_shaders.py.
#ifdef MW2_HAVE_VULKAN
#include <cstdint>
#include <vulkan/vulkan.h>

namespace vk::window_table
{
    // The pipeline for the window's format, made the first time. False where
    // it cannot be, which is not tried again.
    bool Ready(VkDevice device, VkPhysicalDevice physical, VkFormat format);

    struct Draw
    {
        VkCommandBuffer commands;
        uint32_t slot;            // the presenter's frame in flight
        VkImage target;           // TRANSFER_DST, and left so
        VkExtent2D extent;        // the target's size and the frame's
        VkImageView frame;        // SHADER_READ_ONLY, and left so
        const uint32_t* table;    // gpu::DisplayColourTable's 256 entries
    };
    // After Ready. False: nothing was recorded.
    bool Record(const Draw& draw);

    // The views of the window's images, before it is given new ones.
    void ForgetTargets();
    void Destroy();
}
#endif
