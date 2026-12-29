#include "window_table.h"

#ifdef MW2_HAVE_VULKAN
#include "colour_curve.h"
#include "util.h"
#include "../../log.h"

#include <cstring>
#include <iterator>
#include <vector>

namespace
{
#include "shaders/window_table_shaders.inc"

    // At least the presenter's frames in flight: each has its own set and table.
    constexpr uint32_t kSlots = 4;
    constexpr uint32_t kEntries = 256;
    constexpr VkDeviceSize kTableBytes = kEntries * 4 * sizeof(float);

    struct View
    {
        VkImage image;
        VkImageView view;
    };

    // Used by the window's thread alone.
    struct State
    {
        VkDevice device = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        // By the table, and by the curve it is.
        VkPipeline pipelines[2]{};
        VkSampler sampler = VK_NULL_HANDLE;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet sets[kSlots]{};
        VkBuffer tables = VK_NULL_HANDLE;
        VkDeviceMemory tablesMemory = VK_NULL_HANDLE;
        float* mapped = nullptr;
        // What each slot's table was made from.
        bool filled[kSlots]{}, curved[kSlots]{};
        uint32_t held[kSlots][kEntries]{};
        PFN_vkCmdBeginRenderingKHR beginRendering = nullptr;
        PFN_vkCmdEndRenderingKHR endRendering = nullptr;
        std::vector<View> targets;
    };
    State g;
    // A format the pipeline could not be made for, not tried again.
    VkFormat g_failed = VK_FORMAT_UNDEFINED;

    bool Check(VkResult result, const char* what)
    {
        if (result == VK_SUCCESS) return true;
        LOGW("vulkan: the frame straight to the window: %s failed (%d)", what, int(result));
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

    bool MakePipeline()
    {
        VkDescriptorSetLayoutBinding bindings[2]{};
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        for (uint32_t i = 0; i < 2; i++)
        {
            bindings[i].binding = i;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo setInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        setInfo.bindingCount = 2;
        setInfo.pBindings = bindings;
        if (!Check(vkCreateDescriptorSetLayout(g.device, &setInfo, nullptr, &g.setLayout), "the set layout"))
            return false;
        VkPipelineLayoutCreateInfo layoutInfo{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &g.setLayout;
        if (!Check(vkCreatePipelineLayout(g.device, &layoutInfo, nullptr, &g.layout), "the pipeline layout"))
            return false;

        const VkShaderModule vertex = Module(kWindowVertex), fragment = Module(kWindowFragment);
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
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                    VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;
        const VkDynamicState dynamics[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamics;
        VkPipelineRenderingCreateInfoKHR rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR };
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachmentFormats = &g.format;

        VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        info.pNext = &rendering;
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
        bool made = vertex && fragment;
        for (VkBool32 curve = 0; curve < 2; curve++)
        {
            const VkSpecializationMapEntry entry{ 0, 0, sizeof curve };
            const VkSpecializationInfo special{ 1, &entry, sizeof curve, &curve };
            stages[1].pSpecializationInfo = &special;
            made = made && Check(vkCreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &info, nullptr,
                                                           &g.pipelines[curve]), "the pipeline");
        }
        if (vertex) vkDestroyShaderModule(g.device, vertex, nullptr);
        if (fragment) vkDestroyShaderModule(g.device, fragment, nullptr);
        return made;
    }

    bool MakeTables()
    {
        VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        info.size = kTableBytes * kSlots;
        info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (!Check(vkCreateBuffer(g.device, &info, nullptr, &g.tables), "the tables' buffer")) return false;
        VkMemoryRequirements needs{};
        vkGetBufferMemoryRequirements(g.device, g.tables, &needs);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(g.physical, &memory);
        const uint32_t type = vk::util::FindMemory(memory, needs.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) return false;
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = type;
        void* mapped = nullptr;
        if (!Check(vkAllocateMemory(g.device, &allocate, nullptr, &g.tablesMemory), "the tables' memory") ||
            !Check(vkBindBufferMemory(g.device, g.tables, g.tablesMemory, 0), "binding the tables' memory") ||
            !Check(vkMapMemory(g.device, g.tablesMemory, 0, VK_WHOLE_SIZE, 0, &mapped), "mapping the tables"))
            return false;
        g.mapped = static_cast<float*>(mapped);
        return true;
    }

    bool MakeDescriptors()
    {
        // The frame is fetched, never filtered.
        VkSamplerCreateInfo sampler{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!Check(vkCreateSampler(g.device, &sampler, nullptr, &g.sampler), "the sampler")) return false;

        const VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSlots },
                                               { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSlots } };
        VkDescriptorPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        poolInfo.maxSets = kSlots;
        poolInfo.poolSizeCount = uint32_t(std::size(sizes));
        poolInfo.pPoolSizes = sizes;
        if (!Check(vkCreateDescriptorPool(g.device, &poolInfo, nullptr, &g.pool), "the descriptor pool")) return false;
        const VkDescriptorSetLayout layouts[kSlots] = { g.setLayout, g.setLayout, g.setLayout, g.setLayout };
        VkDescriptorSetAllocateInfo allocate{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        allocate.descriptorPool = g.pool;
        allocate.descriptorSetCount = kSlots;
        allocate.pSetLayouts = layouts;
        if (!Check(vkAllocateDescriptorSets(g.device, &allocate, g.sets), "the descriptor sets")) return false;
        for (uint32_t i = 0; i < kSlots; i++)
        {
            const VkDescriptorBufferInfo table{ g.tables, i * kTableBytes, kTableBytes };
            VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            write.dstSet = g.sets[i];
            write.dstBinding = 1;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            write.pBufferInfo = &table;
            vkUpdateDescriptorSets(g.device, 1, &write, 0, nullptr);
        }
        return true;
    }

    // Ten bits a channel, taken to eight as display_table.cpp takes them.
    void Fill(uint32_t slot, const uint32_t* table)
    {
        if (g.filled[slot] && std::memcmp(table, g.held[slot], sizeof g.held[slot]) == 0) return;
        float* const out = g.mapped + slot * kEntries * 4;
        vk::colour_curve::Curve curve;
        g.curved[slot] = vk::colour_curve::Fit(table, curve);
        for (uint32_t i = 0; i < (g.curved[slot] ? vk::colour_curve::kTerms : kEntries); i++)
            for (uint32_t c = 0; c < 3; c++)
                out[i * 4 + c] = g.curved[slot] ? curve.channels[c][i]
                                                : float(vk::colour_curve::Step(vk::colour_curve::Ten(table[i], c))) / 255.0f;
        LOGI("vulkan: the display's colour table is %s", g.curved[slot] ? "a curve, worked out a pixel" : "looked up");
        std::memcpy(g.held[slot], table, sizeof g.held[slot]);
        g.filled[slot] = true;
    }

    VkImageView ViewOf(VkImage image)
    {
        for (const View& view : g.targets)
            if (view.image == image) return view.view;
        VkImageViewCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = g.format;
        info.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkImageView view = VK_NULL_HANDLE;
        if (!Check(vkCreateImageView(g.device, &info, nullptr, &view), "a view")) return VK_NULL_HANDLE;
        g.targets.push_back({ image, view });
        return view;
    }
}

bool vk::window_table::Ready(VkDevice device, VkPhysicalDevice physical, VkFormat format)
{
    if (g.pipelines[0] && g.format == format) return true;
    if (format == g_failed) return false;
    Destroy();
    g.device = device;
    g.physical = physical;
    g.format = format;
    g.beginRendering = PFN_vkCmdBeginRenderingKHR(vkGetDeviceProcAddr(device, "vkCmdBeginRenderingKHR"));
    g.endRendering = PFN_vkCmdEndRenderingKHR(vkGetDeviceProcAddr(device, "vkCmdEndRenderingKHR"));
    // An sRGB window would encode what is written once more.
    const bool plain = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_R8G8B8A8_UNORM;
    if (plain && g.beginRendering && g.endRendering && MakePipeline() && MakeTables() && MakeDescriptors())
    {
        LOGI("vulkan: the frame can go straight to the window through the display's colour table");
        return true;
    }
    LOGW("vulkan: the frame cannot go straight to the window (format %d)", int(format));
    Destroy();
    g_failed = format;
    return false;
}

bool vk::window_table::Record(const Draw& draw)
{
    if (!g.pipelines[0] || draw.slot >= kSlots) return false;
    const VkImageView target = ViewOf(draw.target);
    if (!target) return false;
    // This slot's last frame is done with both: the presenter waited for its fence.
    Fill(draw.slot, draw.table);
    const VkDescriptorImageInfo image{ g.sampler, draw.frame, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    write.dstSet = g.sets[draw.slot];
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(g.device, 1, &write, 0, nullptr);

    const VkCommandBuffer commands = draw.commands;
    vk::util::Barrier(commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkRenderingAttachmentInfoKHR attachment{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR };
    attachment.imageView = target;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfoKHR rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO_KHR };
    rendering.renderArea = { { 0, 0 }, draw.extent };
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    g.beginRendering(commands, &rendering);
    const VkViewport viewport{ 0.0f, 0.0f, float(draw.extent.width), float(draw.extent.height), 0.0f, 1.0f };
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &rendering.renderArea);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipelines[g.curved[draw.slot]]);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &g.sets[draw.slot], 0, nullptr);
    vkCmdDraw(commands, 3, 1, 0, 0);
    g.endRendering(commands);
    vk::util::Barrier(commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    return true;
}

void vk::window_table::ForgetTargets()
{
    for (const View& view : g.targets) vkDestroyImageView(g.device, view.view, nullptr);
    g.targets.clear();
}

void vk::window_table::Destroy()
{
    if (!g.device) return;
    ForgetTargets();
    if (g.pool) vkDestroyDescriptorPool(g.device, g.pool, nullptr);
    if (g.sampler) vkDestroySampler(g.device, g.sampler, nullptr);
    if (g.tables) vkDestroyBuffer(g.device, g.tables, nullptr);
    if (g.tablesMemory) vkFreeMemory(g.device, g.tablesMemory, nullptr);
    for (VkPipeline pipeline : g.pipelines)
        if (pipeline) vkDestroyPipeline(g.device, pipeline, nullptr);
    if (g.layout) vkDestroyPipelineLayout(g.device, g.layout, nullptr);
    if (g.setLayout) vkDestroyDescriptorSetLayout(g.device, g.setLayout, nullptr);
    g = State{};
}
#endif
