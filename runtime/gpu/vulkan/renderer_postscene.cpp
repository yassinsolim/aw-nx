// MW2_POST_SCENE: the title's scene draws into its frame, at the scene's size.
// post_scene.h has the rule and says why; docs/rendering.md has the frame's
// end as it was traced. Here: the images, and what the renderer asks at a
// draw, a resolve, a clear and a frame's end.
//
// The images of a size of the part, each exactly that size, made the first
// time the size is used:
//   * the image aside, of the frame's format, that the scene draws into the
//     frame's surface are drawn into instead, and that one linear blit takes
//     over the frame;
//   * the scene's part itself, copied as it is at each colour resolve of the
//     whole scene beside the copy the part is stretched into (one for each of
//     that address's frame copies, as the copies themselves are): a draw in
//     the part binds it where the title's fetch names that copy, and so reads
//     the scene's texels one for one.
// The scene's size changes in play (MW2_SCENE_DYNAMIC), so nothing here waits
// for the graphics chip: a new image is cleared in the frame's own commands,
// and there are three places for the images of a size where two sizes are
// kept, so a third size has its place at once and the one longest unused is
// let go when the chip is done with the last commands that named it.
//
// With the key unset every function here returns at its first line.
#include "renderer_state.h"
#include "post_scene.h"
#include "texture_cache.h"
#include "../texture.h"
#include "../../log.h"
#include "../../report.h"

#include <bit>
#include <map>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        // Places for the images of a size: one more than the sizes kept.
        constexpr uint32_t kPlaces = 3;

        // The images of one size of the part.
        struct Held
        {
            post_scene::Size size{};
            // The image aside; a new one is cleared before its first draw.
            Target aside;
            bool asideNew = false;
            // The image aside sharpened at its own size, which the stretch
            // then takes over the frame (MW2_SCENE_SHARPEN); made at its
            // first sharpening, and drawn over whole each time.
            Target sharp;
            // The scene's part as a resolve of the whole scene found it, its
            // colour [0] and its depth [1], beside the copy that resolve
            // stretched it into or left without (Resolved::hollow): the
            // copy's address, and a part for each of the address's frame
            // copies (a frame's draws sample its own while the next frame's
            // resolve writes another: ResolveRing).
            struct Kept
            {
                Resolved parts[kFrameSlots];
                uint32_t of = 0;
            } kept[2];
            // The command buffer that last named one of the images: the
            // frame slot it is recorded in, and its submission's serial.
            uint32_t usedSlot = 0;
            uint64_t usedSerial = 0;
        };

        struct PostScene
        {
            bool on = false;
            // MW2_POST_SCENE_TURN: so many world frames with it and so many
            // without, in turn; `resting` in the turn without.
            unsigned turn = 0, turnFrames = 0;
            bool resting = false;
            post_scene::Run run;
            // The surface the last frame was presented from.
            TargetKey frame{};
            bool frameKnown = false;
            Held held[kPlaces];
            // How many sizes' images are kept: two, or one
            // (MW2_POST_SCENE_SIZES=1: a third less memory, and the images
            // made again whenever the scene's size steps back).
            uint32_t kept = kPlaces - 1;
            // The size's images the open run draws into, and those the next
            // opening draw would.
            uint32_t drawing = 0, asked = 0;
            // The draw being made is in the part: where its fetch names a
            // copy with a kept part it binds the part.
            bool sampling = false;
            // For the report.
            uint64_t frames = 0, draws = 0, drawsThisFrame = 0, stretches = 0, partsKept = 0;
            uint64_t sizesMade = 0, sizesLetGo = 0, sizesWaitedFor = 0, noPlace = 0;
            std::map<uint64_t, uint64_t> byPixelShader;
        } p;

#include "shaders/scene_sharpen_shaders.inc"

        // MW2_SCENE_SHARPEN=<1 to 100>: the image aside sharpened at its own
        // size before the stretch takes it over the frame (a clamped unsharp
        // mask, shaders/scene_sharpen.comp): a third of the frame's pixels at
        // 58% of the scene's width, where a filter over the stretched frame
        // (MW2_SHARPEN) costs all of them and sharpens the interface with it.
        // A compute pass: a graphics pipeline of its own would disturb the
        // descriptor sets the renderer bound once for the command buffer, and
        // the interface drawn after the stretch lost its textures (a PC run,
        // December 2026). Where the frame's format cannot be a storage image
        // the part is stretched as it is.
        struct Sharpener
        {
            float strength = 0.0f;   // 0 to 1; 0, off
            bool failed = false;
            VkFormat format = VK_FORMAT_UNDEFINED;
            VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
            VkPipelineLayout layout = VK_NULL_HANDLE;
            VkPipeline pipeline = VK_NULL_HANDLE;
            VkSampler sampler = VK_NULL_HANDLE;
            VkDescriptorPool pool = VK_NULL_HANDLE;
            // One for each place, naming its image aside and its sharpened
            // image: written again only for new images in its place, which
            // are made after the graphics chip is done with every command of
            // the ones before.
            VkDescriptorSet sets[kPlaces]{};
            VkImageView named[kPlaces]{};
            // Stretches that took the sharpened part, and those that went
            // without it for want of room on the chip.
            uint64_t sharpened = 0, roomless = 0;
        } sh;

        // shaders/scene_sharpen.comp's push constants and group.
        struct SharpenPush
        {
            float params[4];
        };
        constexpr uint32_t kSharpenGroup = 8;

        void DestroySharpener()
        {
            if (sh.pool) vkDestroyDescriptorPool(g.device, sh.pool, nullptr);
            if (sh.sampler) vkDestroySampler(g.device, sh.sampler, nullptr);
            if (sh.pipeline) vkDestroyPipeline(g.device, sh.pipeline, nullptr);
            if (sh.layout) vkDestroyPipelineLayout(g.device, sh.layout, nullptr);
            if (sh.setLayout) vkDestroyDescriptorSetLayout(g.device, sh.setLayout, nullptr);
            const float strength = sh.strength;
            const bool failed = sh.failed;
            sh = Sharpener{};
            sh.strength = strength;
            sh.failed = failed;
        }

        // The pipeline and the rest of it, made at the first sharpening for
        // the frame's format; false where the part is stretched as it is.
        bool SharpenerFor(VkFormat format)
        {
            if (sh.strength <= 0.0f || sh.failed) return false;
            if (sh.pipeline) return sh.format == format;
            const auto fail = [](const char* why) {
                LOGW("renderer: the scene's part is stretched over the frame unsharpened: %s (MW2_SCENE_SHARPEN)", why);
                DestroySharpener();
                sh.failed = true;
                return false;
            };
            // The shader writes eight bits a channel, red first.
            if (format != VK_FORMAT_R8G8B8A8_UNORM) return fail("the frame is not of eight bits a channel");
            VkFormatProperties properties{};
            vkGetPhysicalDeviceFormatProperties(g.physical, format, &properties);
            if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))
                return fail("the frame's format cannot be a storage image");
            sh.format = format;

            VkDescriptorSetLayoutBinding bindings[2]{};
            bindings[0].binding = 0;
            bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bindings[0].descriptorCount = 1;
            bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            bindings[1].binding = 1;
            bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            bindings[1].descriptorCount = 1;
            bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            VkDescriptorSetLayoutCreateInfo setInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
            setInfo.bindingCount = 2;
            setInfo.pBindings = bindings;
            if (vkCreateDescriptorSetLayout(g.device, &setInfo, nullptr, &sh.setLayout) != VK_SUCCESS)
                return fail("no set layout");
            const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SharpenPush) };
            VkPipelineLayoutCreateInfo layoutInfo{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
            layoutInfo.setLayoutCount = 1;
            layoutInfo.pSetLayouts = &sh.setLayout;
            layoutInfo.pushConstantRangeCount = 1;
            layoutInfo.pPushConstantRanges = &range;
            if (vkCreatePipelineLayout(g.device, &layoutInfo, nullptr, &sh.layout) != VK_SUCCESS)
                return fail("no pipeline layout");

            VkShaderModuleCreateInfo moduleInfo{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
            moduleInfo.codeSize = sizeof kSceneSharpen;
            moduleInfo.pCode = kSceneSharpen;
            VkShaderModule module = VK_NULL_HANDLE;
            if (vkCreateShaderModule(g.device, &moduleInfo, nullptr, &module) != VK_SUCCESS)
                return fail("its shader was refused");
            VkComputePipelineCreateInfo info{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
            info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            info.stage.module = module;
            info.stage.pName = "main";
            info.layout = sh.layout;
            const bool made =
                vkCreateComputePipelines(g.device, VK_NULL_HANDLE, 1, &info, nullptr, &sh.pipeline) == VK_SUCCESS;
            vkDestroyShaderModule(g.device, module, nullptr);
            if (!made)
            {
                sh.pipeline = VK_NULL_HANDLE;
                return fail("its pipeline could not be made");
            }

            // Read texel for texel (texelFetch): the sampler's filter is not used.
            VkSamplerCreateInfo sampler{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
            sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
            sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (vkCreateSampler(g.device, &sampler, nullptr, &sh.sampler) != VK_SUCCESS) return fail("no sampler");
            const VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kPlaces },
                                                    { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kPlaces } };
            VkDescriptorPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
            poolInfo.maxSets = kPlaces;
            poolInfo.poolSizeCount = 2;
            poolInfo.pPoolSizes = sizes;
            if (vkCreateDescriptorPool(g.device, &poolInfo, nullptr, &sh.pool) != VK_SUCCESS)
                return fail("no descriptor pool");
            VkDescriptorSetLayout layouts[kPlaces];
            for (VkDescriptorSetLayout& layout : layouts) layout = sh.setLayout;
            VkDescriptorSetAllocateInfo allocate{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            allocate.descriptorPool = sh.pool;
            allocate.descriptorSetCount = kPlaces;
            allocate.pSetLayouts = layouts;
            if (vkAllocateDescriptorSets(g.device, &allocate, sh.sets) != VK_SUCCESS) return fail("no descriptor sets");
            return true;
        }

        // The image the sharpened part is written into, the image aside's
        // size and format; false where there is no memory for it.
        bool SharpImage(Held& held)
        {
            Target& sharp = held.sharp;
            if (sharp.image) return true;
            sharp = Target{};
            sharp.width = held.aside.width;
            sharp.height = held.aside.height;
            sharp.scale = 1;
            sharp.format = held.aside.format;
            sharp.guestFormat = held.aside.guestFormat;
            sharp.samples = VK_SAMPLE_COUNT_1_BIT;
            if (MakeImage(sharp, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT))
                return true;
            sharp = Target{};
            return false;
        }

        // The image aside, sharpened, into `held.sharp`, which is left in the
        // layout the stretch's blit reads; the image aside is an attachment
        // again afterwards. Outside any pass.
        void SharpenPart(Held& held, uint32_t index)
        {
            Target& aside = held.aside;
            Target& sharp = held.sharp;
            if (sh.named[index] != aside.view)
            {
                const VkDescriptorImageInfo images[2] = {
                    { sh.sampler, aside.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                    { VK_NULL_HANDLE, sharp.view, VK_IMAGE_LAYOUT_GENERAL },
                };
                VkWriteDescriptorSet writes[2]{};
                for (uint32_t i = 0; i < 2; i++)
                {
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = sh.sets[index];
                    writes[i].dstBinding = i;
                    writes[i].descriptorCount = 1;
                    writes[i].descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                 : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    writes[i].pImageInfo = &images[i];
                }
                vkUpdateDescriptorSets(g.device, 2, writes, 0, nullptr);
                sh.named[index] = aside.view;
            }
            RecordBarrier(aside.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                          kColourStages, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            // What it held is written over whole, once the last stretch has read it.
            RecordBarrier(sharp.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          0, VK_ACCESS_SHADER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            const SharpenPush push{ { sh.strength, 0.0f, 0.0f, 0.0f } };
            const uint32_t groupsX = (sharp.width + kSharpenGroup - 1) / kSharpenGroup;
            const uint32_t groupsY = (sharp.height + kSharpenGroup - 1) / kSharpenGroup;
            const VkPipeline pipeline = sh.pipeline;
            const VkPipelineLayout layout = sh.layout;
            const VkDescriptorSet set = sh.sets[index];
            Record([=](VkCommandBuffer command) {
                vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
                vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
                vkCmdPushConstants(command, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
                vkCmdDispatch(command, groupsX, groupsY, 1);
            });
            RecordBarrier(sharp.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            RecordBarrier(aside.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_ACCESS_SHADER_READ_BIT, kColourAccess,
                          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, kColourStages);
            PassTimesMark("the scene's part sharpened at its own size %ux%u", sharp.width, sharp.height);
            sh.sharpened++;
        }

        // An image of these is named by the command buffer being recorded.
        void Use(Held& held)
        {
            held.usedSlot = g.slot;
            held.usedSerial = g.submissionSerial + 1;
        }

        // The graphics chip is done with every command that named them.
        bool Finished(const Held& held)
        {
            return !held.usedSerial || SubmissionFinished(held.usedSlot, held.usedSerial);
        }

        // With the graphics chip done with them.
        void Destroy(Held& held)
        {
            for (Held::Kept& kept : held.kept)
            for (Resolved& part : kept.parts)
            {
                if (!part.image) continue;
                // The texture cache's entries hold the part's views.
                vk::textures::ForgetView(part.view);
                vk::textures::ForgetView(part.gammaView);
                if (part.view) vkDestroyImageView(g.device, part.view, nullptr);
                if (part.gammaView) vkDestroyImageView(g.device, part.gammaView, nullptr);
                if (part.attachmentView) vkDestroyImageView(g.device, part.attachmentView, nullptr);
                DestroyResolveVolume(part);
                vkDestroyImage(g.device, part.image, nullptr);
                if (part.memory) vkFreeMemory(g.device, part.memory, nullptr);
            }
            if (held.aside.image) DestroyTarget(held.aside);
            if (held.sharp.image) DestroyTarget(held.sharp);
            held = Held{};
        }

        // The part over the frame: one linear blit of the whole image aside
        // over the frame's rectangle of its surface, or of the image aside
        // sharpened first (MW2_SCENE_SHARPEN). Outside any pass.
        void Stretch()
        {
            Target* const frame = FindTarget(p.frame);
            Held& held = p.held[p.drawing];
            Target& aside = held.aside;
            if (!frame || !aside.image) return;
            EndPass();
            PassTimesBetween();
            const post_scene::Stretch over = post_scene::Over(
                { aside.width, aside.height },
                { std::min(p.run.frame.width, frame->width), std::min(p.run.frame.height, frame->height) });
            // Nothing of what the surface held is left where all of it is covered.
            if (!over.to.x && !over.to.y && over.to.width >= frame->width && over.to.height >= frame->height)
                LetGoOf(*frame);
            else TakeBack(*frame);
            // Sharpened where the chip has room for it, by the scene's last
            // windows (State::Scene::sharpenRoom), or where its share is fixed.
            const bool room = !g.scene.stepping || g.scene.sharpenRoom;
            const bool sharpened = room && aside.view && SharpenerFor(aside.format) && SharpImage(held);
            if (!room && sh.strength > 0.0f && !sh.failed) sh.roomless++;
            if (sharpened) SharpenPart(held, p.drawing);
            // The sharpened part is left ready to be read by the blit (SharpenPart).
            const VkImage from =
                sharpened ? held.sharp.image : BeginReadingColour(aside, { 0, 0 }, aside.width, aside.height);
            RecordBarrier(frame->image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                          kColourStages, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkImageBlit blit{};
            blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            blit.srcOffsets[0] = { over.from.x, over.from.y, 0 };
            blit.srcOffsets[1] = { over.from.x + int32_t(over.from.width), over.from.y + int32_t(over.from.height), 1 };
            blit.dstSubresource = blit.srcSubresource;
            blit.dstOffsets[0] = { over.to.x, over.to.y, 0 };
            blit.dstOffsets[1] = { over.to.x + int32_t(over.to.width), over.to.y + int32_t(over.to.height), 1 };
            const VkImage into = frame->image;
            Record([=](VkCommandBuffer command) {
                vkCmdBlitImage(command, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               into, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            });
            RecordBarrier(frame->image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_ACCESS_TRANSFER_WRITE_BIT, kColourAccess,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, kColourStages);
            if (!sharpened) EndReadingColour(aside);
            PassTimesMark("the frame's scene draws stretched over the frame %ux%u to %ux%u", over.from.width,
                          over.from.height, over.to.width, over.to.height);
            Use(held);
            p.stretches++;
        }

        // An image could not be made: the frame goes on as the title draws it.
        void GiveUp(const char* why)
        {
            LOGW("renderer: MW2_POST_SCENE is off for the rest of the run: %s", why);
            if (p.run.unstretched) Stretch();
            p.run = post_scene::Run{};
            p.on = false;
            if (p.sampling)
            {
                p.sampling = false;
                g.resolveEpoch++;
            }
        }

        // A part of these is all there is of an address's newest copy.
        bool HasTheOnly(const Held& held)
        {
            for (const Held::Kept& kept : held.kept)
            {
                const auto ring = kept.of ? g.resolvedTo.find(ResolveKey(kept.of, &kept == &held.kept[1]))
                                          : g.resolvedTo.end();
                if (ring == g.resolvedTo.end()) continue;
                const uint32_t newest = ring->second.newest;
                const Resolved& copy = ring->second.copies[newest];
                if (copy.hollow && kept.parts[newest].writtenFrame == copy.writtenFrame) return true;
            }
            return false;
        }

        // More sizes are held than are kept: the one longest unused goes,
        // once the chip is done with the last commands that named it. Never
        // `current`'s, nor the open run's. Asked before any command of a
        // resolve.
        void LetGo(uint32_t current)
        {
            for (;;)
            {
                uint32_t held = 0, oldest = kPlaces;
                for (uint32_t index = 0; index < kPlaces; index++)
                {
                    if (!p.held[index].size.width) continue;
                    held++;
                    if (index == current || (p.run.open && index == p.drawing) || HasTheOnly(p.held[index])) continue;
                    if (oldest == kPlaces || p.held[index].usedSerial < p.held[oldest].usedSerial) oldest = index;
                }
                if (held <= p.kept || oldest == kPlaces) return;
                // A render pass and framebuffer of Vulkan 1.1's hold a
                // target's view, and those are let go of all at once
                // (DestroyTarget): there the device is waited for.
                if (vk::pipeline::LegacyMode())
                {
                    RetireBeforeDestroy();
                    p.sizesWaitedFor++;
                }
                else if (!Finished(p.held[oldest])) return;
                Destroy(p.held[oldest]);
                p.sizesLetGo++;
            }
        }

        // The images of a size, or null while there is no place for them:
        // every place holds another size that the chip is still drawing
        // with. Asked before any command of a resolve.
        Held* HeldFor(post_scene::Size size, uint32_t& index)
        {
            for (index = 0; index < kPlaces; index++)
                if (p.held[index].size == size) return &p.held[index];
            LetGo(kPlaces);
            for (index = 0; index < kPlaces; index++)
                if (!p.held[index].size.width) break;
            if (index == kPlaces) return nullptr;
            p.held[index].size = size;
            p.sizesMade++;
            return &p.held[index];
        }

        // The image aside of a size's, of the frame's format, made at its
        // first use: the pipelines are then the ones the frame's surface has.
        // Null where it was made for another format (a title that presents
        // from surfaces of two formats): that frame is drawn as the title
        // draws it.
        Target* Aside(uint32_t index, const Target& frame)
        {
            Held& held = p.held[index];
            Target& aside = held.aside;
            if (aside.image) return aside.format == frame.format ? &aside : nullptr;
            aside = Target{};
            aside.width = held.size.width;
            aside.height = held.size.height;
            aside.scale = 1;
            aside.format = frame.format;
            aside.guestFormat = frame.guestFormat;
            aside.samples = VK_SAMPLE_COUNT_1_BIT;
            aside.stretches = frame.stretches;
            // TRANSFER_DST for the clear a new one is given; SAMPLED where it
            // is sharpened before the stretch.
            const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                            VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                            (sh.strength > 0.0f ? VK_IMAGE_USAGE_SAMPLED_BIT : VkImageUsageFlags(0));
            if (!MakeImage(aside, usage, VK_IMAGE_ASPECT_COLOR_BIT))
            {
                aside = Target{};
                GiveUp("no memory for the image the frame's scene draws go into");
                return nullptr;
            }
            held.asideNew = true;
            // The scene's size changes in play: the first few are said.
            if (p.sizesMade <= 4)
                LOGI("renderer: %ux%u image for the title's scene draws into its %ux%u frame, stretched over it"
                     " once (MW2_POST_SCENE)", aside.width, aside.height, p.run.frame.width, p.run.frame.height);
            return &aside;
        }

        // A new image aside leaves UNDEFINED and is cleared, in the frame's
        // own commands and outside any pass: the set-up buffer a new target
        // of the title's is cleared in (ClearNewTarget) is waited for, and
        // with it every frame the chip still has.
        void ClearNew(Held& held)
        {
            EndPass();
            PassTimesBetween();
            const VkImage image = held.aside.image;
            RecordBarrier(image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          0, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            Record([=](VkCommandBuffer command) {
                const VkClearColorValue black{};
                const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                vkCmdClearColorImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
            });
            RecordBarrier(image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_ACCESS_TRANSFER_WRITE_BIT, kColourAccess,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, kColourStages);
            held.asideNew = false;
        }

        // The part a copy's last resolve kept, in a size's images.
        const Resolved* PartIn(uint32_t index, uint32_t address, uint32_t ring, const Resolved& copy)
        {
            const Held::Kept& kept = p.held[index].kept[copy.depth];
            const Resolved& part = kept.parts[ring];
            return part.view && kept.of == address && part.writtenFrame == copy.writtenFrame ? &part : nullptr;
        }

        // What the registers and the bindings say of a draw into the frame's
        // surface (post_scene::Draw), and the kept part it samples.
        post_scene::Draw FactsOf(const gpu::RegisterFile& r, gpu::EdramMode mode, const shader::Translation& pixel,
                                 const VkRect2D& scissor, post_scene::Size& scenePart, uint32_t& sceneHeld)
        {
            post_scene::Draw draw;
            const uint32_t mask = r[gpu::RB_COLOR_MASK] & 0xF;
            draw.writesColour = mode != gpu::EdramMode::DepthOnly && mask;
            if (!draw.writesColour) return draw;
            const gpu::DepthControl depth{ r[gpu::RB_DEPTHCONTROL] };
            draw.flat = !depth.ZEnable() && !depth.StencilEnable();
            const gpu::ColorControl control{ r[gpu::RB_COLORCONTROL] };
            draw.replaces = mask == 0xF && gpu::BlendControl{ r[gpu::RB_BLENDCONTROL0] }.IsPassThrough() &&
                            !(control.AlphaTest() && control.AlphaFunc() != 7) && !control.AlphaToMask();
            draw.covers = scissor.offset.x <= 0 && scissor.offset.y <= 0 &&
                          int64_t(scissor.offset.x) + scissor.extent.width >= p.run.frame.width &&
                          int64_t(scissor.offset.y) + scissor.extent.height >= p.run.frame.height;
            bool copies = false, others = false;
            for (uint32_t bits = pixel.textureMask; bits; bits &= bits - 1)
            {
                const uint32_t slot = uint32_t(std::countr_zero(bits));
                gpu::TextureFetch fetch;
                for (uint32_t i = 0; i < 6; i++) fetch.d[i] = r[gpu::kConstantBaseFetch + slot * 6 + i];
                if (!fetch.IsTexture() || (!fetch.BaseAddress() && !fetch.MipAddress())) continue;
                const ResolveRing* const ring = ResolvedAt(fetch);
                const Resolved* const copy = ring ? &ring->copies[ring->newest] : nullptr;
                if (!copy || !copy->view) { others = true; continue; }
                copies = true;
                if (copy->depth || draw.readsScene) continue;
                for (uint32_t index = 0; index < kPlaces; index++)
                    if (const Resolved* const part = PartIn(index, fetch.BaseAddress(), ring->newest, *copy))
                    {
                        draw.readsScene = true;
                        scenePart = { part->width, part->height };
                        sceneHeld = index;
                        break;
                    }
            }
            draw.readsOnlyCopies = copies && !others;
            return draw;
        }
    }

    void StartPostScene()
    {
        if (!post_scene::Asked() && !PlayTurnWants(kPlayPost)) return;
        if (!g.scene.on)
        {
            LOGI("renderer: MW2_POST_SCENE does nothing here: the scene is never drawn smaller (MW2_SCENE_DYNAMIC,"
                 " MW2_SCENE_SHARE)");
            return;
        }
        p.on = p.run.on = true;
        p.turn = unsigned(env::Number("MW2_POST_SCENE_TURN"));
        if (env::Number("MW2_POST_SCENE_SIZES") == 1) p.kept = 1;
        // MW2_SCENE_SHARPEN: the strength in percent, 100 the most; unset or 0 off.
        const uint64_t strength = std::min<uint64_t>(env::Number("MW2_SCENE_SHARPEN"), 100);
        sh.strength = float(strength) / 100.0f;
        LOGI("renderer: while the scene is drawn smaller, the title's scene draws into its frame are drawn at the"
             " scene's size and stretched over the frame once (MW2_POST_SCENE)%s",
             strength ? ", sharpened at that size first (MW2_SCENE_SHARPEN)" : "");
        if (strength)
            LOGI("renderer: the scene's part is sharpened at %llu%% before its stretch where the graphics chip has"
                 " room for it: a clamped unsharp mask over the part's own texels (MW2_SCENE_SHARPEN)",
                 (unsigned long long)strength);
    }

    void StopPostScene()
    {
        for (Held& held : p.held) Destroy(held);
        DestroySharpener();
        p.run = post_scene::Run{};
        p.on = p.frameKnown = p.sampling = false;
    }

    void PostSceneReport()
    {
        if (!p.partsKept && !p.draws) return;
        LOGI("renderer: the title's scene draws into its frame were drawn at the scene's size in %llu frames: %llu"
             " draws, %llu stretches over the frame; the scene's part was kept %llu times; images for a size of the"
             " part were made %llu times and let go %llu times, %llu of those after waiting for the graphics chip;"
             " %llu resolves of the scene found no place for their size yet",
             (unsigned long long)p.frames, (unsigned long long)p.draws, (unsigned long long)p.stretches,
             (unsigned long long)p.partsKept, (unsigned long long)p.sizesMade, (unsigned long long)p.sizesLetGo,
             (unsigned long long)p.sizesWaitedFor, (unsigned long long)p.noPlace);
        if (sh.sharpened || sh.roomless)
            LOGI("renderer: %llu of those stretches took the part sharpened at its size, %llu went without it, the"
                 " graphics chip having no room for it (MW2_SCENE_SHARPEN)",
                 (unsigned long long)sh.sharpened, (unsigned long long)sh.roomless);
        if constexpr (diag::kOn)
            for (const auto& [shader, draws] : p.byPixelShader)
                LOGI("renderer:   %llu of those draws with pixel shader %016llX", (unsigned long long)draws,
                     (unsigned long long)shader);
    }

    Resolved* PostScenePartFor(uint32_t destination, const Target& source, uint32_t x, uint32_t y, uint32_t width,
                               uint32_t height)
    {
        if (!p.on) return nullptr;
        const auto ring = g.resolvedTo.find(ResolveKey(destination, source.depth));
        if (ring == g.resolvedTo.end()) return nullptr;
        const uint32_t newest = ring->second.newest, last = (newest + kFrameSlots - 1) % kFrameSlots;
        for (Held& held : p.held)
        {
            Held::Kept& kept = held.kept[source.depth];
            if (kept.of != destination) continue;
            // The draws up to here may have sampled the last frame's part.
            if (ring->second.copies[last].hollow &&
                kept.parts[last].writtenFrame == ring->second.copies[last].writtenFrame)
                Use(held);
            // What this resolve puts into the copy, a part kept of it before
            // does not have.
            kept.parts[newest].writtenFrame = UINT64_MAX;
        }
        const bool whole = !p.resting && DrawnSmaller(source) && source.scale == 1 && !x && !y &&
                           width == g.scene.width && height == g.scene.height;
        if (!whole) return nullptr;
        uint32_t index = 0;
        Held* const held = HeldFor({ source.drawnWidth, source.drawnHeight }, index);
        if (!held)
        {
            p.noPlace++;
            return nullptr;
        }
        Held::Kept& kept = held->kept[source.depth];
        if (kept.of != destination)
        {
            // The parts of another address's copies until now.
            if (const auto other = g.resolvedTo.find(ResolveKey(kept.of, source.depth)); other != g.resolvedTo.end())
                PostSceneFill(kept.of, other->second.newest, other->second.copies[other->second.newest]);
            for (Resolved& other : kept.parts) other.writtenFrame = UINT64_MAX;
            kept.of = destination;
        }
        Resolved& part = kept.parts[newest];
        if (!MakeResolveImage(part, held->size.width, held->size.height, 1, source.format, source.depth, true))
        {
            GiveUp("no memory for the scene's part");
            return nullptr;
        }
        // Not this copy's until it is written.
        part.writtenFrame = UINT64_MAX;
        LetGo(index);
        Use(*held);
        return &part;
    }

    void PostSceneKeepPart(Resolved& part, const Target& source, VkImage sourceImage)
    {
        const VkImageAspectFlags all = source.depth ? kDepthAspects : VK_IMAGE_ASPECT_COLOR_BIT;
        // After the draws that sampled this part's last contents.
        RecordBarrier(part.image, all,
                      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      0, VK_ACCESS_TRANSFER_WRITE_BIT, kShaderStages, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkImageCopy copy{};
        copy.srcSubresource = { VkImageAspectFlags(source.depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                : VK_IMAGE_ASPECT_COLOR_BIT), 0, 0, 1 };
        copy.dstSubresource = copy.srcSubresource;
        copy.extent = { source.drawnWidth, source.drawnHeight, 1 };
        const VkImage into = part.image;
        Record([=](VkCommandBuffer command) {
            vkCmdCopyImage(command, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           into, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        });
        RecordBarrier(part.image, all,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT, kShaderStages);
        part.writtenFrame = g.frames;
        p.partsKept++;
        PassTimesMark(source.depth ? "the scene's depth kept %ux%u"
                                   : "the scene's part kept for the frame's scene draws %ux%u", source.drawnWidth,
                      source.drawnHeight);
    }

    const Resolved* PostSceneOnly(uint32_t address, uint32_t ring, const Resolved& copy, uint64_t& key)
    {
        for (uint32_t index = 0; index < kPlaces; index++)
            if (const Resolved* const part = PartIn(index, address, ring, copy))
            {
                key |= uint64_t(index + 1) << 36;
                return part;
            }
        return nullptr;
    }

    void PostSceneFill(uint32_t address, uint32_t ring, Resolved& copy)
    {
        if (!copy.hollow) return;
        copy.hollow = false;
        uint64_t key = 0;
        const Resolved* const part = PostSceneOnly(address, ring, copy, key);
        if (!part) return;
        const VkImageAspectFlags all = copy.depth ? kDepthAspects : VK_IMAGE_ASPECT_COLOR_BIT;
        RecordBarrier(part->image, all,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                      kShaderStages | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        RecordBarrier(copy.image, all,
                      VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      0, VK_ACCESS_TRANSFER_WRITE_BIT, kShaderStages, VK_PIPELINE_STAGE_TRANSFER_BIT);
        // As a resolve stretches it (SceneBlit).
        VkImageBlit blit{};
        blit.srcSubresource = { VkImageAspectFlags(copy.depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                              : VK_IMAGE_ASPECT_COLOR_BIT), 0, 0, 1 };
        blit.dstSubresource = blit.srcSubresource;
        blit.srcOffsets[1] = { int32_t(part->width) - 1, int32_t(part->height) - 1, 1 };
        blit.dstOffsets[1] = { int32_t(copy.width), int32_t(copy.height), 1 };
        const VkImage from = part->image, to = copy.image;
        const VkFilter filter = copy.depth ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        Record([=](VkCommandBuffer command) {
            vkCmdBlitImage(command, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
        });
        for (const VkImage image : { from, to })
        {
            const bool read = image == from;
            RecordBarrier(image, all,
                          read ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          read ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT, kShaderStages);
        }
        PassTimesMark("a scene's copy filled from its part %ux%u", copy.width, copy.height);
    }

    void PostSceneBeforeResolve(const TargetKey& source, bool clearsColour)
    {
        if (!p.on || !p.frameKnown || !(source == p.frame)) return;
        if (p.run.BeforeRead()) Stretch();
        if (clearsColour) p.run.Cleared();
    }

    void PostSceneCleared(const Target& target)
    {
        if (!p.on || !p.frameKnown || !p.run.open) return;
        if (FindTarget(p.frame) == &target) p.run.Cleared();
    }

    Target* PostSceneTarget(const gpu::RegisterFile& r, const TargetKey& colourKey, const Target& colour,
                            gpu::EdramMode mode, const shader::Translation& pixel, const VkRect2D& scissor)
    {
        if (!p.on) return nullptr;
        Target* part = nullptr;
        // Once a draw that is not the scene's has gone into the frame's
        // surface nothing after it is, and nothing is asked of it.
        if (p.frameKnown && !p.resting && !p.run.closed && colourKey == p.frame &&
            colour.samples == VK_SAMPLE_COUNT_1_BIT && colour.scale == 1 && colour.stretches)
        {
            post_scene::Size scenePart{};
            uint32_t sceneHeld = 0;
            post_scene::Draw draw = FactsOf(r, mode, pixel, scissor, scenePart, sceneHeld);
            // An opening draw needs the image of its part's size: where
            // that cannot be made it is no opening.
            Target* aside = nullptr;
            if (p.run.Opens(draw, scenePart))
            {
                aside = Aside(sceneHeld, colour);
                if (!p.on) return nullptr;
                if (!aside) draw.readsScene = false;
            }
            const post_scene::Answer answer = p.run.Before(draw, scenePart);
            if (answer.stretchFirst) Stretch();
            if (answer.place == post_scene::Place::Part)
            {
                if (!p.run.open) p.asked = sceneHeld;
                Held& held = p.held[p.run.open ? p.drawing : p.asked];
                if (held.asideNew) ClearNew(held);
                Use(held);
                part = &held.aside;
            }
        }
        // A fetch's answer is kept by its six dwords (TexturesFor), and the
        // same fetch names the stretched copy in a draw outside the part.
        if ((part != nullptr) != p.sampling)
        {
            p.sampling = part != nullptr;
            g.resolveEpoch++;
        }
        return part;
    }

    void PostSceneRewrite(VkViewport& viewport, VkRect2D& scissor)
    {
        post_scene::Viewport view{ viewport.x, viewport.y, viewport.width, viewport.height };
        post_scene::Rect cut{ scissor.offset.x, scissor.offset.y, scissor.extent.width, scissor.extent.height };
        post_scene::ToPart(view, cut, p.run.Drawing(), p.run.frame);
        viewport.x = view.x;
        viewport.y = view.y;
        viewport.width = view.width;
        viewport.height = view.height;
        scissor.offset = { cut.x, cut.y };
        scissor.extent = { cut.width, cut.height };
    }

    void PostSceneDrew(uint64_t pixelShader)
    {
        if (!p.run.open) p.drawing = p.asked;
        p.run.Drew();
        p.draws++;
        p.drawsThisFrame++;
        if constexpr (diag::kOn) p.byPixelShader[pixelShader]++;
    }

    const Resolved* PostSceneReads(uint32_t address, uint32_t ring, const Resolved& copy, uint64_t& key)
    {
        if (!p.sampling) return nullptr;
        const uint32_t index = p.run.open ? p.drawing : p.asked;
        const Resolved* const part = PartIn(index, address, ring, copy);
        // The part's entry in the texture cache is its own, by the size's images.
        if (part) key |= uint64_t(index + 1) << 36;
        return part;
    }

    float PostSceneShare(const Target& colour)
    {
        if (!p.on || !p.run.frame.width || !p.run.frame.height) return 1.0f;
        for (const Held& held : p.held)
            if (&held.aside == &colour) return float(held.size.Pixels()) / float(p.run.frame.Pixels());
        return 1.0f;
    }

    void PostSceneSwap(const Resolved& frame)
    {
        if (!p.on) return;
        if (p.run.AtFrameEnd()) Stretch();
        if (p.sampling)
        {
            p.sampling = false;
            g.resolveEpoch++;
        }
        p.frame = frame.from;
        // A surface of the scene's own width is one of the scene's, drawn
        // smaller itself (renderer_scene.cpp): no frame to stretch a part over.
        p.frameKnown = frame.from.pitch != 0 && !frame.from.depth && frame.scale == 1 &&
                       frame.from.pitch != g.scene.pitch;
        p.run.frame = { frame.width, frame.height };
        if (p.drawsThisFrame) p.frames++;
        p.drawsThisFrame = 0;
    }

    void PostSceneFrame(bool world)
    {
        if (!p.on || !p.turn || !world) return;
        if (!p.turnFrames && !p.resting) report::Variant("post at the scene's size");
        if (++p.turnFrames < p.turn) return;
        p.turnFrames = 0;
        p.resting = !p.resting;
        report::Variant(p.resting ? "post at the frame's size" : "post at the scene's size");
    }

    void PostSceneSet(bool on)
    {
        if (p.on) p.resting = !on;
    }
}

#endif  // MW2_HAVE_VULKAN
