#include "toast_draw.h"

#ifdef MW2_HAVE_VULKAN
#include "util.h"
#include "../../log.h"
#include "../../toast.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <vector>

namespace
{
#include "shaders/toast_shaders.inc"

    // At least the presenter's frames in flight: each has its own descriptor set.
    constexpr uint32_t kSlots = 4;
    // The picture's format, as toast.h's pixels are laid out.
    constexpr VkFormat kPictureFormat = VK_FORMAT_B8G8R8A8_UNORM;

    // shaders/toast.frag's push constants.
    struct Push
    {
        float place[4];
        float shown[4];
    };

    // A swapchain image as the pass draws into it.
    struct Target
    {
        VkImage image;
        VkImageView view;
        VkFramebuffer framebuffer;
    };

    struct State
    {
        VkDevice device = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet sets[kSlots]{};
        // A render pass rather than dynamic rendering: the legacy path's
        // devices (pipeline.h, LegacyMode) have none, and show it too.
        VkRenderPass pass = VK_NULL_HANDLE;
        std::vector<Target> targets;
        // The popup's picture, and the buffer it is copied in by.
        VkImage picture = VK_NULL_HANDLE;
        VkDeviceMemory pictureMemory = VK_NULL_HANDLE;
        VkImageView pictureView = VK_NULL_HANDLE;
        VkBuffer staging = VK_NULL_HANDLE;
        VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        uint32_t width = 0, height = 0;
        uint64_t serial = 0;   // the popup the picture is of (toast::Shown)
    };
    State g;
    // Record and ForgetTargets on the window's thread, Destroy on its way out.
    std::mutex g_lock;
    // A format the pipeline could not be made for, not tried again.
    VkFormat g_failed = VK_FORMAT_UNDEFINED;

    bool Check(VkResult result, const char* what)
    {
        if (result == VK_SUCCESS) return true;
        LOGW("vulkan: the achievement popup: %s failed (%d)", what, int(result));
        return false;
    }

    template <size_t N>
    VkShaderModule Module(const uint32_t (&words)[N])
    {
        VkShaderModuleCreateInfo info{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        info.codeSize = sizeof words;
        info.pCode = words;
        VkShaderModule module = VK_NULL_HANDLE;
        Check(vkCreateShaderModule(g.device, &info, nullptr, &module), "a shader");
        return module;
    }

    // One colour attachment, the swapchain image, kept as it was: the
    // picture is blended over the frame already in it.
    bool MakePass()
    {
        VkAttachmentDescription attachment{};
        attachment.format = g.format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference colour{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colour;
        VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        info.attachmentCount = 1;
        info.pAttachments = &attachment;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        return Check(vkCreateRenderPass(g.device, &info, nullptr, &g.pass), "the render pass");
    }

    bool MakePipeline()
    {
        VkDescriptorSetLayoutBinding binding{};
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo setInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        setInfo.bindingCount = 1;
        setInfo.pBindings = &binding;
        if (!Check(vkCreateDescriptorSetLayout(g.device, &setInfo, nullptr, &g.setLayout), "the set layout"))
            return false;

        VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push) };
        VkPipelineLayoutCreateInfo layoutInfo{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &g.setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &range;
        if (!Check(vkCreatePipelineLayout(g.device, &layoutInfo, nullptr, &g.layout), "the pipeline layout"))
            return false;

        const VkShaderModule vertex = Module(kToastVertex), fragment = Module(kToastFragment);
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo input{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        // Over the frame by the picture's alpha; the window's alpha is left alone.
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.blendEnable = VK_TRUE;
        attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        attachment.colorBlendOp = VK_BLEND_OP_ADD;
        attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.alphaBlendOp = VK_BLEND_OP_ADD;
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        VkPipelineColorBlendStateCreateInfo blend{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;
        const VkDynamicState dynamics[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamics;

        VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        info.renderPass = g.pass;
        info.subpass = 0;
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &input;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &multisample;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = g.layout;
        const bool made = vertex && fragment &&
            Check(vkCreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &info, nullptr, &g.pipeline), "the pipeline");
        if (vertex) vkDestroyShaderModule(g.device, vertex, nullptr);
        if (fragment) vkDestroyShaderModule(g.device, fragment, nullptr);
        return made;
    }

    bool MakeDescriptors()
    {
        VkSamplerCreateInfo sampler{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!Check(vkCreateSampler(g.device, &sampler, nullptr, &g.sampler), "the sampler")) return false;

        VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSlots };
        VkDescriptorPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        poolInfo.maxSets = kSlots;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        if (!Check(vkCreateDescriptorPool(g.device, &poolInfo, nullptr, &g.pool), "the descriptor pool")) return false;
        VkDescriptorSetLayout layouts[kSlots];
        std::fill(std::begin(layouts), std::end(layouts), g.setLayout);
        VkDescriptorSetAllocateInfo allocate{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        allocate.descriptorPool = g.pool;
        allocate.descriptorSetCount = kSlots;
        allocate.pSetLayouts = layouts;
        return Check(vkAllocateDescriptorSets(g.device, &allocate, g.sets), "the descriptor sets");
    }

    void DestroyPicture()
    {
        if (g.pictureView) vkDestroyImageView(g.device, g.pictureView, nullptr);
        if (g.picture) vkDestroyImage(g.device, g.picture, nullptr);
        if (g.pictureMemory) vkFreeMemory(g.device, g.pictureMemory, nullptr);
        if (g.staging) vkDestroyBuffer(g.device, g.staging, nullptr);
        if (g.stagingMemory) vkFreeMemory(g.device, g.stagingMemory, nullptr);
        g.pictureView = VK_NULL_HANDLE;
        g.picture = VK_NULL_HANDLE;
        g.pictureMemory = VK_NULL_HANDLE;
        g.staging = VK_NULL_HANDLE;
        g.stagingMemory = VK_NULL_HANDLE;
        g.mapped = nullptr;
        g.width = g.height = 0;
        g.serial = 0;
    }

    bool MakePicture(uint32_t width, uint32_t height)
    {
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(g.physical, &memory);

        VkImageCreateInfo image{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = kPictureFormat;
        image.extent = { width, height, 1 };
        image.mipLevels = 1;
        image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (!Check(vkCreateImage(g.device, &image, nullptr, &g.picture), "the picture")) return false;
        VkMemoryRequirements needs{};
        vkGetImageMemoryRequirements(g.device, g.picture, &needs);
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = vk::util::FindMemory(memory, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (allocate.memoryTypeIndex == UINT32_MAX ||
            !Check(vkAllocateMemory(g.device, &allocate, nullptr, &g.pictureMemory), "the picture's memory") ||
            !Check(vkBindImageMemory(g.device, g.picture, g.pictureMemory, 0), "the picture's memory"))
            return false;
        VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        view.image = g.picture;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = kPictureFormat;
        view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        if (!Check(vkCreateImageView(g.device, &view, nullptr, &g.pictureView), "the picture's view")) return false;

        VkBufferCreateInfo buffer{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        buffer.size = VkDeviceSize(width) * height * 4;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (!Check(vkCreateBuffer(g.device, &buffer, nullptr, &g.staging), "the picture's buffer")) return false;
        vkGetBufferMemoryRequirements(g.device, g.staging, &needs);
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = vk::util::FindMemory(memory, needs.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (allocate.memoryTypeIndex == UINT32_MAX ||
            !Check(vkAllocateMemory(g.device, &allocate, nullptr, &g.stagingMemory), "the picture's buffer") ||
            !Check(vkBindBufferMemory(g.device, g.staging, g.stagingMemory, 0), "the picture's buffer") ||
            !Check(vkMapMemory(g.device, g.stagingMemory, 0, VK_WHOLE_SIZE, 0, &g.mapped), "the picture's buffer"))
            return false;
        g.width = width;
        g.height = height;
        return true;
    }

    // A new popup's picture into the image, by this frame's commands.
    bool Upload(const vk::toast_draw::Draw& draw, const toast::Picture& picture, uint64_t serial)
    {
        // The other frames in flight may still read the image: a popup's
        // start, not every frame.
        if (g.picture) draw.settle();
        if (picture.width != g.width || picture.height != g.height || !g.picture)
        {
            DestroyPicture();
            if (!MakePicture(picture.width, picture.height))
            {
                DestroyPicture();
                return false;
            }
        }
        std::memcpy(g.mapped, picture.pixels.data(), picture.pixels.size());
        vk::util::Barrier(draw.commands, g.picture, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          0, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copy.imageExtent = { picture.width, picture.height, 1 };
        vkCmdCopyBufferToImage(draw.commands, g.staging, g.picture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        vk::util::Barrier(draw.commands, g.picture, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        g.serial = serial;
        LOGI("toast: a popup of %ux%u is shown", picture.width, picture.height);
        return true;
    }

    void DestroyTargets()
    {
        for (const Target& target : g.targets)
        {
            vkDestroyFramebuffer(g.device, target.framebuffer, nullptr);
            vkDestroyImageView(g.device, target.view, nullptr);
        }
        g.targets.clear();
    }

    void DestroyAll()
    {
        if (!g.device) return;
        DestroyTargets();
        DestroyPicture();
        if (g.pool) vkDestroyDescriptorPool(g.device, g.pool, nullptr);
        if (g.sampler) vkDestroySampler(g.device, g.sampler, nullptr);
        if (g.pipeline) vkDestroyPipeline(g.device, g.pipeline, nullptr);
        if (g.layout) vkDestroyPipelineLayout(g.device, g.layout, nullptr);
        if (g.setLayout) vkDestroyDescriptorSetLayout(g.device, g.setLayout, nullptr);
        if (g.pass) vkDestroyRenderPass(g.device, g.pass, nullptr);
        g = State{};
    }

    // For the swapchain's format, on the presenter's device.
    bool Create(VkDevice device, VkPhysicalDevice physical, VkFormat format)
    {
        if (g.pipeline && g.format == format) return true;
        if (format == g_failed) return false;
        DestroyAll();
        g.device = device;
        g.physical = physical;
        g.format = format;
        if (!MakePass() || !MakePipeline() || !MakeDescriptors())
        {
            LOGW("vulkan: achievements are not shown over the game: the popup's pipeline could not be made");
            DestroyAll();
            g_failed = format;
            return false;
        }
        return true;
    }

    // The swapchain image's framebuffer, made the first time it is drawn into.
    VkFramebuffer TargetFramebuffer(VkImage image, VkExtent2D extent)
    {
        for (const Target& target : g.targets)
            if (target.image == image) return target.framebuffer;
        VkImageViewCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = g.format;
        info.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkImageView view = VK_NULL_HANDLE;
        if (!Check(vkCreateImageView(g.device, &info, nullptr, &view), "the window's view")) return VK_NULL_HANDLE;
        VkFramebufferCreateInfo framebufferInfo{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        framebufferInfo.renderPass = g.pass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = &view;
        framebufferInfo.width = extent.width;
        framebufferInfo.height = extent.height;
        framebufferInfo.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        if (!Check(vkCreateFramebuffer(g.device, &framebufferInfo, nullptr, &framebuffer), "the window's framebuffer"))
        {
            vkDestroyImageView(g.device, view, nullptr);
            return VK_NULL_HANDLE;
        }
        g.targets.push_back({ image, view, framebuffer });
        return framebuffer;
    }
}

bool vk::toast_draw::Record(const Draw& draw)
{
    const toast::Shown shown = toast::Now();
    if (!shown.picture || draw.slot >= kSlots || !draw.extent.width || !draw.extent.height) return false;
    std::lock_guard lock(g_lock);
    if (!Create(draw.device, draw.physical, draw.targetFormat)) return false;
    if (shown.serial != g.serial && !Upload(draw, *shown.picture, shown.serial)) return false;
    const VkFramebuffer target = TargetFramebuffer(draw.target, draw.extent);
    if (!target) return false;

    // At the middle of the game's picture, a little below its top edge: in
    // the 4:3 picture the 4:3 frame's top, not the window's. A twelfth of
    // the picture tall (toast::HeightFor) whatever size it was drawn at --
    // the app draws it for the screen, which the window may be smaller than
    // (its resolution setting) -- and never wider than the picture.
    const bool framed = draw.frameTo.x > draw.frameFrom.x && draw.frameTo.y > draw.frameFrom.y;
    const float fromX = framed ? float(draw.frameFrom.x) : 0.0f, fromY = framed ? float(draw.frameFrom.y) : 0.0f;
    const float toX = framed ? float(draw.frameTo.x) : float(draw.extent.width);
    const float toY = framed ? float(draw.frameTo.y) : float(draw.extent.height);
    const float tall = float(toast::HeightFor(uint32_t(toY - fromY)));
    const float scale = std::min(tall / float(g.height), (toX - fromX) * 0.94f / float(g.width));
    const float width = float(g.width) * scale, height = float(g.height) * scale;
    const float x = fromX + (toX - fromX - width) / 2;
    const float y = fromY + std::max(8.0f, (toY - fromY) * 0.035f);

    const VkCommandBuffer commands = draw.commands;
    const VkDescriptorSet set = g.sets[draw.slot];
    VkDescriptorImageInfo image{ g.sampler, g.pictureView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(g.device, 1, &write, 0, nullptr);

    vk::util::Barrier(commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo begin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    begin.renderPass = g.pass;
    begin.framebuffer = target;
    begin.renderArea = { { 0, 0 }, draw.extent };
    vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);

    // The triangle covers the window, and the scissor keeps it to the picture.
    const VkViewport viewport{ 0, 0, float(draw.extent.width), float(draw.extent.height), 0, 1 };
    const int32_t left = std::max(int32_t(std::floor(x)), 0), top = std::max(int32_t(std::floor(y)), 0);
    const int32_t right = std::min(int32_t(std::ceil(x + width)), int32_t(draw.extent.width));
    const int32_t bottom = std::min(int32_t(std::ceil(y + height)), int32_t(draw.extent.height));
    const VkRect2D scissor{ { left, top }, { uint32_t(std::max(right - left, 0)), uint32_t(std::max(bottom - top, 0)) } };
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipeline);
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &set, 0, nullptr);
    const Push push{ { x, y, x + width, y + height }, { shown.opacity, 0, 0, 0 } };
    vkCmdPushConstants(commands, g.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    if (scissor.extent.width && scissor.extent.height) vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRenderPass(commands);

    vk::util::Barrier(commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    return true;
}

void vk::toast_draw::ForgetTargets()
{
    std::lock_guard lock(g_lock);
    if (g.device) DestroyTargets();
}

void vk::toast_draw::Destroy()
{
    std::lock_guard lock(g_lock);
    DestroyAll();
}
#endif
