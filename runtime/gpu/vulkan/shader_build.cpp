#include "shader_build.h"
#include "pipeline.h"
#include "../../diagnostics.h"
#include "../../log.h"
#include "../../heap_owner.h"

#ifndef MW2_SHADER_BUILD
#error "CMake defines MW2_SHADER_BUILD for this file"
#endif
const char vk::shaders::kBuildId[] = MW2_SHADER_BUILD;

#ifdef MW2_HAVE_VULKAN

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <mutex>

namespace
{
    constexpr VkPipelineCreateFlags kLibrary =
        VK_PIPELINE_CREATE_LIBRARY_BIT_KHR | VK_PIPELINE_CREATE_RETAIN_LINK_TIME_OPTIMIZATION_INFO_BIT_EXT;

    VkDevice Device() { return static_cast<VkDevice>(vk::pipeline::Device()); }

    // Diagnostics builds: how many of the programs translated so far took each
    // control-flow form, every 64th, so a level's share through the
    // dispatcher shows in the log.
    void CountForm(uint8_t form)
    {
        if constexpr (diag::kOn)
        {
            static std::mutex lock;
            static uint32_t forms[shader::kFlowForms]{};
            static uint32_t total = 0;
            std::lock_guard held(lock);
            if (form < shader::kFlowForms) forms[form]++;
            if (++total % 64) return;
            LOGI("shaders: %u translated: %u linear, %u forward jumps, %u crossing jumps, %u loops, %u dispatcher",
                 total, forms[shader::kFlowLinear], forms[shader::kFlowForward], forms[shader::kFlowCrossing],
                 forms[shader::kFlowLoops], forms[shader::kFlowDispatcher]);
        }
    }
}

VkFormat vk::shaders::DepthFormat(VkPhysicalDevice physical)
{
    for (VkFormat candidate : { VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT })
    {
        VkFormatProperties format{};
        vkGetPhysicalDeviceFormatProperties(physical, candidate, &format);
        if (format.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) return candidate;
    }
    return VK_FORMAT_UNDEFINED;
}

uint32_t vk::shaders::Scale(VkPhysicalDevice physical, uint32_t asked)
{
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    uint32_t scale = std::clamp(asked, 1u, 3u);
    while (scale > 1 && 4096 * scale > properties.limits.maxImageDimension2D) scale--;
    return scale;
}

uint32_t vk::shaders::ShadowScale(VkPhysicalDevice physical, uint32_t asked, uint32_t scale)
{
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical, &properties);
    uint32_t shadow = std::clamp(asked, 1u, kMaxShadowScale);
    while (shadow > 1 && 4096 * shadow > properties.limits.maxImageDimension2D) shadow--;
    return std::max(shadow, scale);
}

const VkDynamicState vk::shaders::kDynamicStates[] = {
    VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS,
    VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
    VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_CULL_MODE_EXT,
    VK_DYNAMIC_STATE_FRONT_FACE_EXT, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE_EXT,
    VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE_EXT, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP_EXT,
    VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE_EXT, VK_DYNAMIC_STATE_STENCIL_OP_EXT };
const uint32_t vk::shaders::kDynamicStateCount = uint32_t(std::size(vk::shaders::kDynamicStates));

const VkSpecializationInfo* vk::shaders::NoAlphaTest()
{
    static const VkBool32 off = VK_FALSE;
    static const VkSpecializationMapEntry entry{ shader::kAlphaTestSpecId, 0, sizeof off };
    static const VkSpecializationInfo info{ 1, &entry, sizeof off, &off };
    return &info;
}

bool vk::shaders::AlphaTestVariants()
{
    static const bool on = [] {
        const char* env = std::getenv("MW2_EARLY_Z");
        return !(env && env[0] == '0');
    }();
    return on;
}

VkPipelineRasterizationStateCreateInfo vk::shaders::Rasterisation()
{
    VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    // Culling and winding are set per draw (FacesFor).
    raster.lineWidth = 1.0f;
    // Always on, and set per draw: a shadow map drawn without the title's
    // bias shadows the very surfaces it was rendered from.
    raster.depthBiasEnable = VK_TRUE;
    return raster;
}

VkPipeline vk::shaders::MakeLibrary(VkGraphicsPipelineLibraryFlagsEXT part, const VkPipelineShaderStageCreateInfo* stage,
                                    VkGraphicsPipelineCreateInfo info, void* next, uint32_t capture)
{
    VkGraphicsPipelineLibraryCreateInfoEXT library{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT };
    library.pNext = next;
    library.flags = part;
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &library;
    info.flags = kLibrary | capture;
    info.stageCount = stage ? 1 : 0;
    info.pStages = stage;
    info.layout = static_cast<VkPipelineLayout>(vk::pipeline::Layout());
    VkPipeline made = VK_NULL_HANDLE;
    if (vk::pipeline::CreateGraphicsPipeline(&info, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
    return made;
}

namespace
{
    VkPipeline StageLibrary(shader::Type type, VkShaderModule module, VkFormat depthFormat, int& fromCache,
                            const VkSpecializationInfo* specialisation = nullptr, uint32_t capture = 0)
    {
        // Without a render pass, the shader stages learn from their own
        // rendering info whether there is a depth and stencil attachment:
        // one format for every target here, so the libraries still fit all.
        // A fragment library must carry it: without it, the library legally
        // ignores depth and stencil state, and every draw comes out empty.
        VkPipelineRenderingCreateInfoKHR rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR };
        rendering.depthAttachmentFormat = depthFormat;
        rendering.stencilAttachmentFormat = depthFormat;
        VkPipelineCreationFeedbackEXT feedback{};
        VkPipelineCreationFeedbackCreateInfoEXT feedbackInfo{ VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO_EXT };
        feedbackInfo.pPipelineCreationFeedback = &feedback;
        if (vk::pipeline::CreationFeedback()) rendering.pNext = &feedbackInfo;
        VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamic.dynamicStateCount = vk::shaders::kDynamicStateCount;
        dynamic.pDynamicStates = vk::shaders::kDynamicStates;

        VkPipelineShaderStageCreateInfo stage{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stage.module = module;
        stage.pName = "main";
        stage.pSpecializationInfo = specialisation;
        VkGraphicsPipelineCreateInfo info{};
        info.pDynamicState = &dynamic;
        VkPipeline made;
        const VkPipelineDepthStencilStateCreateInfo depth{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        if (type == shader::Type::Vertex)
        {
            VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
            viewport.viewportCount = 1;
            viewport.scissorCount = 1;
            const VkPipelineRasterizationStateCreateInfo raster = vk::shaders::Rasterisation();
            stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
            info.pViewportState = &viewport;
            info.pRasterizationState = &raster;
            made = vk::shaders::MakeLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT, &stage, info,
                                            &rendering, capture);
        }
        else
        {
            // The tests themselves are set per draw (DepthTestsFor).
            stage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            info.pDepthStencilState = &depth;
            made = vk::shaders::MakeLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT, &stage, info, &rendering,
                                            capture);
        }
        if (feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT_EXT)
            fromCache = (feedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT_EXT) ? 1 : 0;
        return made;
    }
}

vk::shaders::Built vk::shaders::Build(shader::Type type, const uint32_t* code, size_t words, bool scaled,
                                      VkFormat depthFormat, uint32_t made, uint32_t capture)
{
    const heap::Owned owned(heap::kShaders);
    Built built;
    built.translation = shader::Translate(type, code, words, scaled,
                                          vk::pipeline::SubgroupPixelRecords()
                                              ? shader::PixelRecord::Subgroup : shader::PixelRecord::Pixel,
                                          vk::pipeline::UniformPixelConstants()
                                              ? shader::PixelConstants::Uniform : shader::PixelConstants::Arena,
                                          vk::pipeline::HostOrderVertices()
                                              ? shader::VertexOrder::Host : shader::VertexOrder::Guest,
                                          vk::pipeline::VertexTexels()
                                              ? shader::VertexArena::Texels : shader::VertexArena::Storage,
                                          vk::pipeline::HardwareHandles() ? shader::PixelArena::Handles
                                              : vk::pipeline::PixelTexels() ? shader::PixelArena::Texels
                                                                            : shader::PixelArena::Storage,
                                          vk::pipeline::UniformVertexConstants()
                                              ? shader::VertexConstants::Uniform : shader::VertexConstants::Arena,
                                          made);
    if (!built.translation.ok) return built;
    CountForm(built.translation.controlFlow);
    VkShaderModuleCreateInfo info{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    info.codeSize = built.translation.spirv.size() * 4;
    info.pCode = built.translation.spirv.data();
    if (vkCreateShaderModule(Device(), &info, nullptr, &built.module) != VK_SUCCESS)
    {
        built.module = VK_NULL_HANDLE;
        return built;
    }
    // The module holds its own copy, and nothing reads this one again: 30 KB
    // of a shader the title may never draw with.
    std::vector<uint32_t>().swap(built.translation.spirv);
    if (vk::pipeline::PipelineLibraries())
    {
        built.library = StageLibrary(type, built.module, depthFormat, built.fromCache, nullptr, capture);
        if (!built.library) built.fromCache = -1;
        int ignored = -1;
        if (built.library && type == shader::Type::Pixel && AlphaTestVariants() &&
            built.translation.OnlyAlphaTestDiscards())
            built.noAlphaTestLibrary = StageLibrary(type, built.module, depthFormat, ignored, NoAlphaTest());
    }
    // A library is the shader compiled, and a pipeline is linked from two of
    // them: the module, the driver's copy of the SPIR-V, is read for nothing
    // after it. On the Switch it goes at once. Kept, the two copies were
    // 70 KB of each shader the title handed over at the menu, 3,946 of them
    // never drawn with. The next level's load let go of those, and 75 s later
    // malloc had 254 MB free in 45,960 pieces of 0.4 MB at most: what stays
    // of a shader, the driver's cache entries, lay between them. Without
    // them letting go gives back 7 KB a shader (3 Dec 2026, the heap census;
    // docs/runtime.md).
#if defined(MW2_SWITCH)
    if (built.library)
    {
        vkDestroyShaderModule(Device(), built.module, nullptr);
        built.module = VK_NULL_HANDLE;
    }
#endif
    return built;
}

void vk::shaders::Destroy(Built& built)
{
    if (built.library) vkDestroyPipeline(Device(), built.library, nullptr);
    if (built.noAlphaTestLibrary) vkDestroyPipeline(Device(), built.noAlphaTestLibrary, nullptr);
    if (built.module) vkDestroyShaderModule(Device(), built.module, nullptr);
    built.library = VK_NULL_HANDLE;
    built.noAlphaTestLibrary = VK_NULL_HANDLE;
    built.module = VK_NULL_HANDLE;
}

#endif
