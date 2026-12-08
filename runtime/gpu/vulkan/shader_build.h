#pragma once
// One shader made ready for the GPU: translated, made a module and, where the
// device has pipeline libraries, compiled on its own as its stage's library.
//
// The game does this as the title loads its shaders (renderer_libraries.cpp),
// and the launcher does it for every shader of the game before the game first
// runs (launcher/precompile.cpp), into the pipeline cache the game then
// starts with. A driver finds a library in that cache only when it is asked
// for exactly the same thing, so both build it here, and everything the
// result depends on -- the depth format, the scale, the pipeline layout --
// is decided here as well.
#include "shader_translator.h"

namespace vk::shaders
{
    // Where a player's copy keeps the pipeline cache the launcher fills,
    // beside game/ and saves/.
    inline constexpr const char* kCacheFile = "shaders/pipelines.bin";

    // What this build's shaders come out as: a SHA-256 CMake takes of the
    // sources that decide it -- the translator, this file, the pipeline
    // layout, the launcher's reader of the game's shaders. Another build's
    // cache holds other shaders.
    extern const char kBuildId[];

    // The pixel shader of a draw that leaves no colour behind (the
    // renderer's WritesNoColour): a program that ends at once, in the
    // console's own microcode, so that it is translated, cached and warmed
    // up as every other shader is, and compiled by the launcher with the
    // game's. Its two control flow words are an `exece` of no instructions
    // and a `nop`.
    inline constexpr uint32_t kNoPixelCode[3] = { 0x00000000, 0x00002000, 0x00000000 };
}

#ifdef MW2_HAVE_VULKAN
#include <vulkan/vulkan.h>

namespace vk::shaders
{
    // The depth and stencil format the renderer draws with on this device:
    // D24S8 where there is one (AMD has none), else D32S8. Undefined if neither.
    VkFormat DepthFormat(VkPhysicalDevice physical);
    // MW2_SCALE as the device can draw it: a surface is at most 4096 of the
    // title's pixels either way, and must fit one of the device's images.
    uint32_t Scale(VkPhysicalDevice physical, uint32_t asked);
    // MW2_SHADOW_SCALE as the device can draw it: the shadow maps' surfaces
    // at 1 to 4 times the title's, and never less than the frame's `scale`.
    constexpr uint32_t kMaxShadowScale = 4;
    uint32_t ShadowScale(VkPhysicalDevice physical, uint32_t asked, uint32_t scale);

    // The dynamic state every pipeline here has, and the rasterisation state
    // every one starts from.
    extern const VkDynamicState kDynamicStates[];
    extern const uint32_t kDynamicStateCount;
    VkPipelineRasterizationStateCreateInfo Rasterisation();

    // A library of one part of a pipeline. `stage` is null for the parts that
    // hold only state. `next` goes on the library's create info chain, and
    // `capture` (vk::pipeline::CaptureFlags) among its flags.
    VkPipeline MakeLibrary(VkGraphicsPipelineLibraryFlagsEXT part, const VkPipelineShaderStageCreateInfo* stage,
                           VkGraphicsPipelineCreateInfo info, void* next = nullptr, uint32_t capture = 0);

    // The specialisation a pixel shader's stage is given for a draw with the
    // alpha test off: shader::kAlphaTestSpecId false.
    const VkSpecializationInfo* NoAlphaTest();
    // Whether pixel shaders are given that form at all; MW2_EARLY_Z=0 keeps
    // the one form for every draw.
    bool AlphaTestVariants();

    struct Built
    {
        shader::Translation translation;          // without its SPIR-V, which the module has
        // Null when it did not translate or the driver refused it; and on the
        // Switch once there is a library, which is all a pipeline is made of.
        VkShaderModule module = VK_NULL_HANDLE;
        VkPipeline library = VK_NULL_HANDLE;      // null on a device without pipeline libraries
        // A pixel shader's library with the alpha test specialised away
        // (shader::kAlphaTestSpecId), for the draws with the test off; only
        // where the test is all that discards (OnlyAlphaTestDiscards).
        VkPipeline noAlphaTestLibrary = VK_NULL_HANDLE;
        // Whether the driver found the library in the pipeline cache: 1 it
        // did, 0 it compiled it, -1 it does not say (or there is no library).
        int fromCache = -1;
    };
    // Any thread: the device, layout and cache are vk::pipeline's.
    // `scaled`: either scale is past 1 (shader::Translate). `made`: the
    // module's form (shader::form), 0 for the one that fits everything.
    // `capture`: the library is compiled with these flags as well
    // (vk::pipeline::CaptureFlags), for a shader whose compiled form is to
    // be looked at.
    Built Build(shader::Type type, const uint32_t* code, size_t words, bool scaled, VkFormat depthFormat,
                uint32_t made = 0, uint32_t capture = 0);
    void Destroy(Built& built);
}
#endif
