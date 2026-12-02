#pragma once
// The achievement popup (toast.h) as the window shows it: its picture blended
// over the top of the game's picture, in the middle, a little below its top
// edge, faded in and out. One draw into the swapchain image after the frame
// was copied into it, in the presenter's own submission, so it is on every
// platform the presenter is (Windows, Linux, Android, the Switch) and is in
// the picture rather than a window of its own: on a phone it never takes a
// touch, and the on-screen controls are drawn over it. A render pass of its
// own rather than dynamic rendering, which the legacy path's devices lack.
//
// The shaders are GLSL beside this file (shaders/toast.frag, and the
// sharpening's triangle), compiled by tools/gen_sharpen_shaders.py into
// shaders/toast_shaders.inc.
#ifdef MW2_HAVE_VULKAN
#include <cstdint>
#include <functional>
#include <vulkan/vulkan.h>

namespace vk::toast_draw
{
    struct Draw
    {
        VkDevice device;
        VkPhysicalDevice physical;
        VkCommandBuffer commands;
        uint32_t slot;                // the presenter's frame in flight
        VkImage target;               // TRANSFER_DST, and left so
        VkFormat targetFormat;
        VkExtent2D extent;
        // Where the game's frame is in the window; the whole window before
        // there is one.
        VkOffset2D frameFrom, frameTo;
        // Waits for the presenter's other frames, before the picture they may
        // read is replaced.
        std::function<void()> settle;
    };
    // The popup up now, if one is: false with none, or where its pipeline
    // could not be made, and nothing was recorded.
    bool Record(const Draw& draw);

    // The views of the swapchain's images, before it is replaced.
    void ForgetTargets();
    void Destroy();
}
#endif
