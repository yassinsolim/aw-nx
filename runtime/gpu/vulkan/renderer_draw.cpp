// A draw: the render target and pass it goes into, its constants and
// textures, the fixed-function state, and the command itself.
#include "renderer_state.h"
#include "shader_build.h"
#include "aliased_clear.h"
#include "../../diagnostics.h"
#include "../../report.h"
#include "texture_cache.h"
#include "../texture.h"
#include "../../guest.h"
#include "../../kernel/physical.h"
#include "../../log.h"
#include "../internal.h"
#include "../draw_cuts.h"
#include "../levers.h"
#include "experiment_gate.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>

#ifdef MW2_HAVE_VULKAN

namespace vk::renderer::detail
{
    namespace
    {
        // MW2_EARLY_Z_TURN: the draws with the alpha test off left on their
        // pixel shaders' one form for every other N world frames, for a
        // comparison within one run (report::Variant).
        bool g_earlyZHeld = false;
        // MW2_LEAN_VS (LeanForms): UINT32_MAX until the key has been read.
        uint32_t g_lean = UINT32_MAX;
        // (MW2_TEXTURE_KEEP is read with the other levers', gpu::levers.)
        namespace answer = vk::textures::answer;
    }

    void EarlyZFrame(bool world)
    {
        static const unsigned turn = [] {
            const char* env = std::getenv("MW2_EARLY_Z_TURN");
            return env ? unsigned(std::strtoul(env, nullptr, 10)) : 0u;
        }();
        if (!turn || !world || !vk::shaders::AlphaTestVariants()) return;
        static unsigned frames = 0;
        if (!frames && !g_earlyZHeld) report::Variant("early-Z on");
        if (++frames < turn) return;
        frames = 0;
        g_earlyZHeld = !g_earlyZHeld;
        report::Variant(g_earlyZHeld ? "early-Z held" : "early-Z on");
    }

    // MW2_LEAN_VS=1 (or live, outputs, window): the forms a draw's vertex shader
    // may be drawn in (renderer_state.h). The consumer's alone.
    uint32_t LeanForms()
    {
        if (g_lean != UINT32_MAX) return g_lean;
        const char* text = env::Text("MW2_LEAN_VS");
        g_lean = !text ? 0u
               : std::strcmp(text, "live") == 0 ? uint32_t(kLeanOutputs | kLeanLive)
               : std::strcmp(text, "outputs") == 0 ? uint32_t(kLeanOutputs)
               : std::strcmp(text, "window") == 0 ? uint32_t(kLeanWindow)
               : diag::kOn && std::strcmp(text, "nothing") == 0 ? uint32_t(kLeanNothing)
               : env::Flag("MW2_LEAN_VS") ? uint32_t(kLeanOutputs | kLeanLive | kLeanWindow) : 0u;
        if (g_lean)
            LOGI("renderer: MW2_LEAN_VS: a vertex shader is drawn in the form made for its draw:%s%s%s",
                 (g_lean & kLeanLive) ? " the outputs its pixel shader can see and no others;"
                     : (g_lean & kLeanOutputs) ? " the outputs its pixel shader reads and no others;" : "",
                 (g_lean & kLeanWindow) ? " no window transform where the viewport's is on;" : "",
                 (g_lean & kLeanNothing) ? " NOTHING drawn of the world (a diagnostic);" : "");
        return g_lean;
    }

    void LeanFormsSet(uint32_t on) { g_lean = on; }

    void ScissorOf(const gpu::RegisterFile& r, VkRect2D& scissor)
    {
        const gpu::ScissorCorner topLeft{ r[gpu::PA_SC_WINDOW_SCISSOR_TL] };
        const gpu::ScissorCorner bottomRight{ r[gpu::PA_SC_WINDOW_SCISSOR_BR] };
        scissor.offset = { int32_t(topLeft.X()), int32_t(topLeft.Y()) };
        scissor.extent = { bottomRight.X() > topLeft.X() ? bottomRight.X() - topLeft.X() : 0,
                           bottomRight.Y() > topLeft.Y() ? bottomRight.Y() - topLeft.Y() : 0 };
    }

    // The viewport is a scale and an offset rather than a rectangle, and
    // PA_CL_VTE_CNTL says which of the six terms apply at all.
    void ViewportOf(const gpu::RegisterFile& r, const VkRect2D& scissor, VkViewport& viewport)
    {
        auto asFloat = [&](uint32_t index) { return std::bit_cast<float>(r[index]); };
        const gpu::ViewportControl control{ r[gpu::PA_CL_VTE_CNTL] };

        // The hardware's transform is `screen = offset + ndc * scale`; Vulkan's is
        // `screen = y + (ndc + 1)/2 * height`, so height = 2*scale and y = offset -
        // scale.
        //
        // Keeping the sign is the whole point. Xenos puts +Y up in clip space and
        // expresses that as a negative Y scale; Vulkan puts +Y down. Taking the
        // magnitude gives a viewport of the right size that draws upside down -- and
        // reverses every triangle's winding with it, so culling discards the frame.
        //
        // A term that is switched off is not absent, it is one: the hardware
        // computes `window = ndc * 1 + 0` and the shader is expected to have
        // emitted window coordinates itself. That is what a pre-transformed
        // vertex is -- D3D9's XYZRHW -- and MW2 clears EDRAM with one. Filling
        // the target's size in instead maps [-1,1] across the whole surface, so
        // a vertex at pixel 1024 lands at NDC 1024 and the primitive is clipped
        // away entirely. Follows Xenia's GetViewportInfo (BSD-3).
        const float xScale = control.XScale() ? asFloat(gpu::PA_CL_VPORT_XSCALE) : 1.0f;
        const float yScale = control.YScale() ? asFloat(gpu::PA_CL_VPORT_XSCALE + 2) : 1.0f;
        const float xOffset = control.XOffset() ? asFloat(gpu::PA_CL_VPORT_XSCALE + 1) : 0.0f;
        const float yOffset = control.YOffset() ? asFloat(gpu::PA_CL_VPORT_XSCALE + 3) : 0.0f;
        float x = xOffset - xScale, y = yOffset - yScale;
        float w = 2.0f * xScale, h = 2.0f * yScale;
        // A viewport of no width is not a transform, it is an unset register.
        if (w == 0.0f || h == 0.0f) { x = float(scissor.offset.x); y = float(scissor.offset.y);
                                      w = float(scissor.extent.width); h = float(scissor.extent.height); }

        viewport.x = x;
        viewport.y = y;
        viewport.width = w;
        viewport.height = h;
        const float zScale = control.ZScale() ? asFloat(gpu::PA_CL_VPORT_XSCALE + 4) : 1.0f;
        const float zOffset = control.ZOffset() ? asFloat(gpu::PA_CL_VPORT_XSCALE + 5) : 0.0f;
        viewport.minDepth = std::clamp(std::min(zOffset, zOffset + zScale), 0.0f, 1.0f);
        viewport.maxDepth = std::clamp(std::max(zOffset, zOffset + zScale), 0.0f, 1.0f);
    }

    // Where a fetch's answer goes in State::recentTextures.
    uint32_t RecentTexture(const uint32_t (&fetch)[6])
    {
        uint64_t h = 0;
        for (uint32_t word : fetch) h = (h ^ word) * 0x9E3779B97F4A7C15ull;
        return uint32_t(h >> 58);
    }

    // What the draw's record holds for each slot a shader samples
    // (vk::textures::Handle), in the stage's own words (bindings.h), each
    // with the kind that stage declares the slot as; slots neither names are
    // left as they are. Where the pixel shaders read the arena as texels a
    // pixel slot is a texel instead, with what else the pixel shader samples
    // it with (bindings::kRecordPixelTexels).
    //
    // `scaled` gets a bit for each slot bound to a resolve's copy, whose image
    // is a whole number of times the size the title gave it: [0] for the
    // frame's scale, [1] for the shadow maps' where it differs.
    void TexturesFor(const gpu::RegisterFile& r, const shader::Translation& vertex,
                     const shader::Translation& pixel, uint32_t* record, uint32_t (&scaled)[2])
    {
        const uint32_t mask = vertex.textureMask | pixel.textureMask;
        scaled[0] = scaled[1] = 0;
        const auto note = [&](uint32_t slot, uint32_t copyScale) {
            if (copyScale) scaled[copyScale == g.scale ? 0 : 1] |= 1u << slot;
        };
        Stopwatch watch(g.textureNanoseconds);
        uint64_t ids[vk::textures::kSlots]{};
        const answer::Moment now{ vk::textures::Epoch(), g.resolveEpoch, vk::textures::Segment() };
        const bool acrossSegments = gpu::levers::TextureKeep();
        for (uint32_t bits = mask; bits; bits &= bits - 1)
        {
            const uint32_t slot = uint32_t(std::countr_zero(bits));
            gpu::TextureFetch fetch;
            for (uint32_t i = 0; i < 6; i++)
                fetch.d[i] = r[gpu::kConstantBaseFetch + slot * 6 + i];
            if (!fetch.IsTexture() || (!fetch.BaseAddress() && !fetch.MipAddress())) continue;

            // The same six dwords as the last draw that bound this slot, with
            // nothing since that could make the lookup answer otherwise or
            // have more to do (vk::textures::Epoch, a resolve): that draw's
            // answer. Most draws keep most of their textures, and the lookup
            // -- two hash tables, the watch -- was a tenth of the consumer.
            //
            // Then the same for any slot: an answer is the fetch's, not the
            // slot's, and within a segment a draw often binds in one slot what
            // an earlier draw bound in another, which the slot's own memory
            // has no way to know.
            //
            // And across the end of a segment: texture_answer.h has the rule
            // and why it holds. MW2_TEXTURE_KEEP=0 forgets every answer at a
            // segment's end, as before.
            State::TextureSlot& kept = g.textureSlots[slot];
            answer::Verdict verdict = answer::Verdict::Lookup;
            if (!g.drawRecord)
            {
                verdict = answer::Judge(kept, fetch.d, now, acrossSegments);
                if (verdict == answer::Verdict::Lookup)
                    if (const State::TextureSlot& recent = g.recentTextures[RecentTexture(fetch.d)];
                        (verdict = answer::Judge(recent, fetch.d, now, acrossSegments)) != answer::Verdict::Lookup)
                        kept = recent;
            }
            if (verdict != answer::Verdict::Lookup)
            {
                g.textureSlotsKept++;
                if (verdict == answer::Verdict::KeepAndRebind)
                {
                    // The first bind of this fetch in this segment, answered
                    // from an earlier one's: what a bind does for the segment
                    // (vk::textures::BoundAgain) is still owed.
                    vk::textures::BoundAgain(kept.id);
                    kept.segment = now.segment;
                    g.textureSlotsAcrossSegments++;
                }
                ids[slot] = kept.id;
                note(slot, kept.copyScale);
                if constexpr (diag::kOn)
                    if (!kept.copyScale && ids[slot] && g.currentSamples > 1)
                        ids[slot] = vk::textures::NoteDrawnInWorld(ids[slot]);
                continue;
            }
            g.textureSlotsLookedUp++;
            const auto keep = [&](uint64_t id, uint32_t copyScale) {
                std::memcpy(kept.fetch, fetch.d, sizeof kept.fetch);
                kept.id = id;
                kept.copyScale = copyScale;
                kept.epoch = now.epoch;
                kept.resolveEpoch = now.resolveEpoch;
                kept.segment = now.segment;
                kept.valid = true;
                g.recentTextures[RecentTexture(fetch.d)] = kept;
            };

            const ResolveRing* const ring = ResolvedAt(fetch);
            const Resolved* newest = ring ? &ring->copies[ring->newest] : nullptr;
            if (newest && newest->view)
            {
                // A copy fetched as a tiled volume is given one from its
                // next resolve on (FillResolveVolume).
                const bool volume = !newest->depth && fetch.Tiled() &&
                                    fetch.Dimension() == gpu::TextureDimension::D3;
                if (volume)
                {
                    const VolumeShape shape{ fetch.Width(), fetch.Height(), fetch.Depth() };
                    VolumeShape& learned = g.fetchedVolume[fetch.BaseAddress()];
                    if (learned != shape)
                    {
                        learned = shape;
                        LOGI("renderer: the texture at %08X is fetched as a %ux%ux%u volume; its copies are"
                             " written into one as well from the next resolve", fetch.BaseAddress(),
                             shape.width, shape.height, shape.depth);
                    }
                }
                // The texture is as wide as the fetch says; the copy was made
                // as wide as the surface's pitch until a fetch said otherwise
                // (State::fetchedWidth).
                else if (!newest->depth && fetch.Width() < newest->width)
                {
                    uint32_t& learned = g.fetchedWidth[fetch.BaseAddress()];
                    if (learned != fetch.Width())
                    {
                        learned = fetch.Width();
                        LOGI("renderer: the texture at %08X is %u wide in a %u-wide surface; its copies are "
                             "made %u wide from the next resolve", fetch.BaseAddress(), learned, newest->width, learned);
                    }
                }
                // The key names the copy, not just the guest address: an id's
                // bindless entry is rewritten only once the GPU is done with the
                // view behind it (ForgetViews), and with a copy per frame slot a
                // shared id would change view every frame. The fetch says
                // whether the sampler linearises, and the two views of one copy
                // are different entries, so that is part of the key too.
                // And so is whether it is the depth's copy or the colour's
                // (ResolveKey), and the copy's volume.
                // A draw in the frame's scene part reads the scene's part
                // itself where its fetch names the copy the part was
                // stretched into (renderer_postscene.cpp): another view, and
                // so another entry. Every draw does where the part is all
                // there is (Resolved::hollow).
                uint64_t key = ResolveKey(fetch.BaseAddress(), newest->depth) |
                               (uint64_t(ring->newest + 1) << 32) |
                               (uint64_t(volume ? 1 : 0) << 35);
                const Resolved* const part = volume ? nullptr
                    : newest->hollow ? PostSceneOnly(fetch.BaseAddress(), ring->newest, *newest, key)
                    : newest->depth ? nullptr : PostSceneReads(fetch.BaseAddress(), ring->newest, *newest, key);
                const Resolved& read = part ? *part : *newest;
                const bool linearise = !volume && !newest->depth && fetch.Linearises() && read.gammaView;
                key |= uint64_t(linearise ? 1 : 0) << 34;
                // An image that changes places with a surface's takes its
                // number along (ExchangeImages), so its entry keeps its view.
                key |= uint64_t(read.number) << 40;
                ids[slot] = volume
                    ? vk::textures::Adopt(key, newest->volumeView, fetch, fetch.Width() * newest->scale,
                                          fetch.Height() * newest->scale, newest->volumeDepth)
                    : vk::textures::Adopt(key, linearise ? read.gammaView : read.view, fetch,
                                          read.width * read.scale, read.height * read.scale);
                if (ids[slot])
                {
                    note(slot, newest->scale);
                    keep(ids[slot], newest->scale);
                    if (g.drawRecord) NoteDrawTexture(slot, fetch, ids[slot], true);
                    continue;
                }
            }
            ids[slot] = vk::textures::Upload(fetch, nullptr);
            keep(ids[slot], 0);
            // MW2_MARK_EMPTY: the world pass is the multisampled one; the
            // interface and the post chain are not. A texture read from an empty
            // block matters when a draw into the world binds it.
            if constexpr (diag::kOn)
                if (ids[slot] && g.currentSamples > 1)
                    ids[slot] = vk::textures::NoteDrawnInWorld(ids[slot]);
            if (g.drawRecord) NoteDrawTexture(slot, fetch, ids[slot], false);
        }
        const bool texels = vk::pipeline::PixelTexels();
        const bool handles = vk::pipeline::HardwareHandles();
        uint32_t* texel = record + bindings::kRecordPixelTexels;
        for (uint32_t bits = pixel.textureMask; bits; bits &= bits - 1)
        {
            const uint32_t slot = uint32_t(std::countr_zero(bits));
            const uint8_t kind = pixel.textureKinds[slot];
            if (!texels)
            {
                record[bindings::kRecordTextures + slot] = vk::textures::Handle(ids[slot], kind);
                continue;
            }
            const float* perTexel = nullptr;
            texel[0] = handles ? vk::textures::HardwareHandle(ids[slot], kind, &perTexel)
                               : vk::textures::Handle(ids[slot], kind, &perTexel);
            // The fetch constant's LOD bias, ten bits of 32nds, and its
            // exponent adjust, six bits, both signed, as the title has them
            // whether or not it names a texture; in a scene surface drawn
            // smaller, the bias moved towards the whole scene's mip
            // (MW2_SCENE_TEXTURE_LOD, g.sceneLodBias).
            const int32_t bias = (int32_t(r[gpu::kConstantBaseFetch + slot * 6 + 4] << 10) >> 22) + g.sceneLodBias;
            const int32_t exponent = int32_t(r[gpu::kConstantBaseFetch + slot * 6 + 3] << 13) >> 26;
            const uint32_t lod = std::bit_cast<uint32_t>(float(bias) * (1.0f / 32.0f));
            texel[1] = handles ? uint32_t(exponent + 127) << 23 | lod >> bindings::kHandleScaleBits
                               : lod | uint32_t(exponent + int32_t(bindings::kTexelExponentBias));
            // The size the title gave the texture: a resolve's copy is its
            // surface's scale times that each way.
            const float larger = (scaled[0] >> slot & 1) ? float(g.scale)
                               : (scaled[1] >> slot & 1) ? float(g.shadowScale) : 1.0f;
            const float size[2] = { perTexel[0] * larger, perTexel[1] * larger };
            std::memcpy(texel + 2, size, sizeof size);
            texel += 4;
            if (kind == 2)
            {
                texel[0] = std::bit_cast<uint32_t>(perTexel[2]);
                texel[1] = texel[2] = texel[3] = 0;
                texel += 4;
            }
        }
        const uint32_t vertexWords = texels ? bindings::kRecordTexelVertexTextures : bindings::kRecordVertexTextures;
        for (uint32_t bits = vertex.textureMask; bits; bits &= bits - 1)
        {
            const uint32_t slot = uint32_t(std::countr_zero(bits));
            record[vertexWords + slot] = vk::textures::Handle(ids[slot], vertex.textureKinds[slot]);
        }
    }

    // The draws the recorder holds back, to be made with one call; on the
    // recorder thread only. A run of indexed draws is one hardware draw, over
    // the indices of all of them; a run of draws without indices is an entry
    // each of one vkCmdDrawMultiEXT, which makes fewer draws than
    // maxMultiDrawCount, never as many.
    constexpr uint32_t kLongestRun = 2048;   // RADV's maxMultiDrawCount

    // Diagnostic, MW2_GPU_EXPERIMENT=scissor|trim: where the graphics chip's
    // time goes. "scissor" draws everything through a 1x1 scissor, so no
    // pixel is shaded; "trim" makes every hardware draw its first triangle
    // alone, so what is left is the cost of the draw itself.
    enum : uint32_t { kExperimentScissor = vk::experiment::kScissor, kExperimentTrim = vk::experiment::kTrim };
    namespace
    {
        // MW2_GPU_EXPERIMENT_AFTER=<seconds> (ExperimentStart): the experiment
        // begins that far into the run instead of at the first draw, so one
        // launch has the same play first without it and then with it
        // (vk::experiment::Gate).
        struct LateExperiment
        {
            vk::experiment::Gate gate;                      // the renderer's thread
            std::chrono::steady_clock::time_point start;    // the renderer's thread
            std::atomic<bool> late{ false };                // set once, before the first frame
            bool begun = false;                             // the recorder's thread
        } g_lateExperiment;
    }
    uint32_t Experiment()
    {
        static const uint32_t asked = [] {
            const char* text = env::Text("MW2_GPU_EXPERIMENT");
            if (!text) return 0u;
            const uint32_t which = vk::experiment::Named(text);
            LOGI("renderer: MW2_GPU_EXPERIMENT=%s%s", text, which ? "" : " is not known");
            return which;
        }();
        if (!asked) return 0;
        return vk::experiment::Active(asked, g_lateExperiment.late.load(std::memory_order_relaxed),
                                      g_lateExperiment.begun);
    }

    void ExperimentStart()
    {
        const char* after = env::Text("MW2_GPU_EXPERIMENT_AFTER");
        if (!after) return;
        const uint32_t asked = vk::experiment::Named(env::Text("MW2_GPU_EXPERIMENT"));
        const uint64_t seconds = vk::experiment::Seconds(after);
        if (!asked || !seconds)
        {
            LOGI("renderer: MW2_GPU_EXPERIMENT_AFTER=%s changes nothing: %s", after,
                 !asked ? "MW2_GPU_EXPERIMENT names no experiment"
                        : "it is not a whole number of seconds from 1 to 86400");
            return;
        }
        LateExperiment& late = g_lateExperiment;
        late.gate = vk::experiment::Gate{ asked, seconds * 1000 };
        late.start = std::chrono::steady_clock::now();
        late.late.store(true, std::memory_order_relaxed);
        LOGI("renderer: MW2_GPU_EXPERIMENT=%s begins %llu s into the run (MW2_GPU_EXPERIMENT_AFTER)",
             vk::experiment::Name(asked), (unsigned long long)seconds);
    }

    void ExperimentFrame()
    {
        LateExperiment& late = g_lateExperiment;
        if (!late.gate.Pending()) return;
        const uint64_t elapsed = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - late.start).count());
        if (!late.gate.Begins(elapsed)) return;
        // In the stream's order, so it is this frame's first draw that has it
        // and no draw of the frame before.
        Record([](VkCommandBuffer) { g_lateExperiment.begun = true; });
        LOGI("renderer: MW2_GPU_EXPERIMENT=%s began after %llu frames, %.1f s into the run"
             " (MW2_GPU_EXPERIMENT_AFTER=%llu)",
             vk::experiment::Name(late.gate.asked), (unsigned long long)g.frames, double(elapsed) / 1000.0,
             (unsigned long long)(late.gate.afterMs / 1000));
    }

    struct Gathering
    {
        VkCommandBuffer command = VK_NULL_HANDLE;
        uint32_t count = 0;
        bool indexed = false;
        uint32_t firstIndex = 0, indexCount = 0, table = 0;
        VkMultiDrawInfoEXT draws[kLongestRun];
        GatheredCounts counts;
    };
    Gathering gathering;

    // A draw as the recorder thread makes it: the state that changed since the
    // last draw in the command buffer, and the draw. Which state changed is
    // decided here, on the consumer, against State::Bound. Everything else the
    // draw needs is in its record, which its entries in a draw table name;
    // the table is the hardware draw's base vertex, and each index says which
    // entry is its own (bindings.h).
    //
    // The draw itself is held back while the draws after it change nothing.
    // The GPU's cost is per hardware draw, whatever its size -- on Adreno
    // about 5 us each, most of a frame of 6,600 -- and an entry of a
    // vkCmdDrawMultiIndexedEXT is one. So a run of indexed draws is one
    // vkCmdDrawIndexed: their indices lie in a row in the index stream, each
    // draw's naming its own entries of the one table, and the run is the
    // first index of the first and the count of them all. Whether a draw
    // joins is the consumer's to say (`joins`, vk::renderer::Draw), which
    // knows where the indices lie; the recorder knows whether the run is
    // still open. Draws without indices have no indices to put in a row: a
    // run of them is one vkCmdDrawMultiEXT, each with its own entries as its
    // first vertex. A run ends at a draw that changes any state and at any
    // other call (MakeGatheredDraws, vk::record::Joining).
    struct DrawOp
    {
        enum : uint32_t
        {
            kPipeline = 1, kViewport = 2, kScissor = 4, kDepthBias = 8, kStencil = 16,
            kIndexBuffer = 32, kIndexed = 64, kFaces = 128, kDepthTests = 256, kPixelConstants = 512,
        };
        uint32_t set = 0;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkViewport viewport{};
        VkRect2D scissor{};
        float depthBias[2]{};
        uint32_t stencil[2]{};
        VkCullModeFlags cullMode = 0;
        VkFrontFace frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        DepthTests depthTests{};
        VkBuffer indexBuffer = VK_NULL_HANDLE;
        VkIndexType indexType = VK_INDEX_TYPE_UINT32;
        // The draw table: its start for a draw with indices, the draw's own
        // first entry for one without.
        uint32_t count = 0, firstIndex = 0, table = 0;
        // Set 2 and where in the slot's share the pixel constants are
        // (bindings::kPixelConstants), and the vertex constants' window
        // (bindings::kVertexConstants), in the order of their bindings.
        VkDescriptorSet memorySet = VK_NULL_HANDLE;
        uint32_t pixelConstants = 0;
        uint32_t vertexWindow = 0;
        bool joins = false;

        void operator()(VkCommandBuffer command) const
        {
            Gathering& run = gathering;
            const bool indexed = set & kIndexed;
            GatheredCounts::Add(run.counts.draws);
            // A draw that changes no state joins the run before it. The draws
            // held back before one that does were made under the state before
            // its own.
            if (!(set & ~uint32_t(kIndexed)) && run.count && run.command == command &&
                run.indexed == indexed &&
                (indexed ? joins : run.count + 1 < std::min(dispatch.multiDraw, kLongestRun)))
            {
                Join(run);
                return;
            }
            MakeGatheredDraws();
            if (set & kPipeline)
                vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            if (set & kViewport) vkCmdSetViewport(command, 0, 1, &viewport);
            if (set & kScissor)
            {
                static const VkRect2D tiny{ { 0, 0 }, { 1, 1 } };
                vkCmdSetScissor(command, 0, 1, Experiment() == kExperimentScissor ? &tiny : &scissor);
            }
            if (set & kDepthBias) vkCmdSetDepthBias(command, depthBias[0], 0.0f, depthBias[1]);
            if (set & kFaces)
            {
                if (dispatch.setCullMode) dispatch.setCullMode(command, cullMode);
                if (dispatch.setFrontFace) dispatch.setFrontFace(command, frontFace);
            }
            if (set & kDepthTests)
            {
                const DepthTests& d = depthTests;
                if (dispatch.setDepthTestEnable)
                {
                    dispatch.setDepthTestEnable(command, d.depthTest);
                    dispatch.setDepthWriteEnable(command, d.depthWrite);
                    dispatch.setDepthCompareOp(command, d.depthCompare);
                    dispatch.setStencilTestEnable(command, d.stencilTest);
                    dispatch.setStencilOp(command, VK_STENCIL_FACE_FRONT_BIT, d.front.failOp,
                                          d.front.passOp, d.front.depthFailOp, d.front.compareOp);
                    dispatch.setStencilOp(command, VK_STENCIL_FACE_BACK_BIT, d.back.failOp,
                                          d.back.passOp, d.back.depthFailOp, d.back.compareOp);
                }
            }
            if (set & kStencil)
            {
                const VkStencilFaceFlags faces[2] = { VK_STENCIL_FACE_FRONT_BIT,
                                                      VK_STENCIL_FACE_BACK_BIT };
                for (uint32_t i = 0; i < 2; i++)
                {
                    const gpu::StencilRefMask state{ stencil[i] };
                    vkCmdSetStencilCompareMask(command, faces[i], state.Mask());
                    vkCmdSetStencilWriteMask(command, faces[i], state.WriteMask());
                    vkCmdSetStencilReference(command, faces[i], state.Reference());
                }
            }
            // The whole arena, as 32-bit indices (EncodeIndices16), or the
            // kept indices' buffer, as 16-bit ones (MW2_INDEX_CACHE).
            if (set & kIndexBuffer) vkCmdBindIndexBuffer(command, indexBuffer, 0, indexType);
            if (set & kPixelConstants)
            {
                static_assert(bindings::kPixelConstants < bindings::kVertexConstants);
                const uint32_t offsets[2] = { pixelConstants, vertexWindow };
                vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        static_cast<VkPipelineLayout>(vk::pipeline::Layout()),
                                        bindings::kArenaSet, 1, &memorySet, DynamicOffsets(), offsets);
            }
            run.command = command;
            run.indexed = indexed;
            Join(run);
        }

        void Join(Gathering& run) const
        {
            if (!run.indexed) run.draws[run.count] = { table, count };
            else if (run.count) run.indexCount += count;
            else
            {
                run.firstIndex = firstIndex;
                run.indexCount = count;
                run.table = table;
            }
            run.count++;
        }
    };
}

void vk::renderer::detail::MakeGatheredDraws()
{
    Gathering& run = gathering;
    if (!run.count) return;
    if (run.count == 1) GatheredCounts::Add(run.counts.alone);
    else
    {
        GatheredCounts::Add(run.counts.runs);
        GatheredCounts::Add(run.counts.inRuns, run.count);
    }
    if (Experiment() == kExperimentTrim)
    {
        if (run.indexed) run.indexCount = std::min(run.indexCount, 3u);
        else
            for (uint32_t i = 0; i < run.count; i++)
                run.draws[i].vertexCount = std::min(run.draws[i].vertexCount, 3u);
    }
    // The table goes in as the base vertex, which the vertex shader takes
    // away from the vertex index again.
    if (run.indexed)
        vkCmdDrawIndexed(run.command, run.indexCount, 1, run.firstIndex, int32_t(run.table), 0);
    else if (run.count == 1)
        vkCmdDraw(run.command, run.draws[0].vertexCount, 1, run.draws[0].firstVertex, 0);
    else
        dispatch.drawMulti(run.command, run.count, run.draws, 1, 0, sizeof(VkMultiDrawInfoEXT));
    run.count = 0;
}

const vk::renderer::detail::GatheredCounts& vk::renderer::detail::Gathered() { return gathering.counts; }

using namespace vk::renderer::detail;

namespace vk::renderer::detail
{
    // One attempt at a draw, in the frame slot being recorded. `full` comes
    // back set when the slot's share of the arena had no room for something
    // the draw copies; nothing of the draw was recorded then, and what it
    // had copied is left where it lies (vk::renderer::Draw).
    void DrawInSlot(const gpu::RegisterFile& r, const DrawCall& call, bool& full);

    // Whether a draw leaves no colour behind, whatever its pixel shader
    // computes. In depth-only mode the console runs no pixel shader at all.
    // With every channel masked it runs one, and that still decides which
    // pixels there are when it kills some, when the alpha test or alpha to
    // coverage reads what it wrote, and when it writes the depth itself or
    // memory: such a draw keeps its shader.
    bool WritesNoColour(const gpu::RegisterFile& r, gpu::EdramMode mode, const shader::Translation& pixel)
    {
        if (mode == gpu::EdramMode::DepthOnly) return true;
        if (r[gpu::RB_COLOR_MASK] & 0xF) return false;
        const gpu::ColorControl control{ r[gpu::RB_COLORCONTROL] };
        return !pixel.kills && !pixel.writesDepth && !pixel.writesMemory && !control.AlphaToMask() &&
               !(control.AlphaTest() && control.AlphaFunc() != 7);
    }
}

void vk::renderer::detail::DrawInSlot(const gpu::RegisterFile& r, const DrawCall& call, bool& full)
{
    // The draw's set-up: its shaders, and the pass and targets that go with it.
    const auto setupFrom = Timing() ? std::chrono::steady_clock::now()
                                    : std::chrono::steady_clock::time_point{};

    const VkPrimitiveTopology topology = TopologyFor(call.primitive);
    if (topology == VK_PRIMITIVE_TOPOLOGY_MAX_ENUM) { Skip("primitive type"); return; }

    gpu::detail::SetCurrentDrawStage("Draw_ShaderFor");
    // Both asked for before either is waited on, so a pair new to the run
    // compiles side by side (AsyncShaders).
    bool vertexCompiling = false, pixelCompiling = false;
    const Shader* vertex = nullptr;
    const Shader* pixel = nullptr;
    {
        Stopwatch watch(g.shaderNanoseconds);
        vertex = ShaderFor(shader::Type::Vertex, call.vertexHash,
                           call.vertexCode, call.vertexWords, &vertexCompiling);
        pixel = ShaderFor(shader::Type::Pixel, call.pixelHash,
                          call.pixelCode, call.pixelWords, &pixelCompiling);
    }
    if (vertexCompiling || pixelCompiling) { Skip("shader compiling in the background"); return; }
    if (!vertex || !pixel) { Skip("shader not translated"); return; }

    VkRect2D scissor{};
    ScissorOf(r, scissor);
    if (!scissor.extent.width || !scissor.extent.height) { Skip("empty scissor"); return; }

    const gpu::SurfaceInfo surface{ r[gpu::RB_SURFACE_INFO] };
    const gpu::ColorInfo colour{ r[gpu::RB_COLOR_INFO] };
    const gpu::DepthInfo depthInfo{ r[gpu::RB_DEPTH_INFO] };
    const gpu::DepthControl depthState{ r[gpu::RB_DEPTHCONTROL] };
    const gpu::ViewportControl viewportControl{ r[gpu::PA_CL_VTE_CNTL] };
    const gpu::EdramMode edramMode = gpu::EdramMode(r[gpu::RB_MODECONTROL] & 7);
    if (!surface.Pitch()) { Skip("no surface pitch"); return; }

    // A draw that writes no colour is drawn with a pixel shader that does
    // nothing and one blend and mask, whatever the title left loaded. The
    // pipeline is then the vertex shader's alone. Named after the leftovers
    // it was a new pipeline at every change of them: under
    // MW2_ASYNC_PIPELINES the sun's shadow casters and the depth prepass
    // were skipped for the frames it compiled in, and the models drawn
    // against that prepass with them.
    const bool depthOnly = DepthOnlyPipelines() && WritesNoColour(r, edramMode, pixel->translation);
    if (depthOnly)
    {
        pixel = ShaderFor(shader::Type::Pixel, NoPixelHash(), vk::shaders::kNoPixelCode,
                          std::size(vk::shaders::kNoPixelCode));
        if (!pixel) { Skip("shader not translated"); return; }
    }

    // MW2_LEAN_VS: the vertex shader's module in the form made for this draw
    // (shader::form) -- the interpolators its pixel shader reads and no
    // others, the record's place only for a pixel shader that takes it, a
    // point size only for points, and no window transform where the
    // viewport's is on. The module that fits everything writes sixteen
    // interpolators, the record and a point size from every vertex of every
    // draw, the depth prepass and the shadow maps included, which read none
    // of them. Only where pipelines are linked from the shaders' libraries:
    // the form's is one more library, compiled by the workers the first time
    // a draw asks, and its pipeline is drawn with only once its optimised
    // link is there (FormPipeline, below). Until then the draw is made with
    // the modules that fit everything, and whatever it reads (constants,
    // vertex data, the record) is made for those in any case: all a form
    // reads, and more. Both compute the position with the same
    // instructions, so a pass drawn with one tests equal against a depth
    // drawn with the other.
    uint32_t forms = 0;
    const Shader* formedVertex = vertex;
    const Shader* formedPixel = pixel;
    if (const uint32_t lean = LeanForms(); lean && vertex->library && pixel->library)
    {
        // The pixel shader of a draw that writes no colour as the module that
        // takes no record: it reads none. Asked for before the vertex
        // shader's form, which leaves the record out only where this module
        // is drawn: the ordinary one reads it. Built on the spot, so it is
        // there unless its build failed.
        const Shader* plain = nullptr;
        if (depthOnly && (lean & (kLeanOutputs | kLeanNothing)))
        {
            plain = ShaderFor(shader::Type::Pixel, NoPixelHash(), vk::shaders::kNoPixelCode,
                              std::size(vk::shaders::kNoPixelCode), nullptr, shader::form::kFormed);
            if (plain && !plain->library) plain = nullptr;
        }
        constexpr uint32_t kEverything = shader::form::kFormed | shader::form::kInterpolators |
                                         shader::form::kRecord | shader::form::kPointSize;
        const bool transformed = viewportControl.XScale() || viewportControl.YScale();
        uint32_t made = kEverything;
        if (diag::kOn && (lean & kLeanNothing) && transformed)
            made = shader::form::kFormed | shader::form::kNothing | shader::form::kNoWindow;
        else
        {
            // A pixel shader declares every register it reads, its own scratch
            // among them; the vertex shader writes the ones it can see.
            const uint32_t outputs = depthOnly ? 0u
                : (lean & kLeanLive) ? pixel->translation.interpolatorsLive | shader::form::kDeclared
                                     : pixel->translation.interpolatorMask;
            if (lean & kLeanOutputs)
                made = shader::form::kFormed | outputs |
                       (plain ? 0u : shader::form::kRecord) |
                       (topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? shader::form::kPointSize : 0u);
            if ((lean & kLeanWindow) && transformed) made |= shader::form::kNoWindow;
        }
        if (made != kEverything)
        {
            bool waiting = false;
            const Shader* const formed = ShaderFor(shader::Type::Vertex, call.vertexHash, call.vertexCode,
                                                   call.vertexWords, &waiting, made);
            if (formed && formed->library)
            {
                formedVertex = formed;
                forms = made;
            }
        }
        if (plain)
        {
            formedPixel = plain;
            forms |= kPlainPixel;
        }
    }

    // MW2 clears EDRAM by drawing rectangles with the depth test ALWAYS, depth
    // writes on and the viewport transform off (see ClearAliasedDepth).
    const bool clearRectangles = call.primitive == 8 && depthState.ZWrite() &&
                                 depthState.ZFunc() == 7 &&
                                 !viewportControl.XScale() && !viewportControl.YScale();

    // The depth-only form. Answered before the targets are sized, because the
    // rectangle's scissor is left at its reset value -- 8192 square -- and
    // letting that decide how tall a surface is makes every depth buffer in the
    // frame the largest one this runtime allows.
    //
    // Not every such rectangle empties EDRAM. D3D's Clear of part of a depth
    // surface is drawn the same way -- the tiles it covers whole as one
    // rectangle of a surface half as wide at 4x, the columns and rows round
    // them as strips of the surface itself -- and with the depth it was asked
    // for. Advanced Warfare writes the nearest depth so into the middle of the
    // sun's far shadow map, the part the near map is read for, to have the
    // casters there fail the depth test: once in the pass' command buffer
    // before the casters, and once more after the buffer has run, before the
    // casters a worker did not get to record, which the title then draws
    // itself. Answered by emptying every depth image, the second emptied the
    // map the buffer's casters had just been drawn into: the far shadows were
    // those of the casters drawn after it, none in most frames and all of
    // them in a frame whose buffer was not ready, and they came and went with
    // the workers' timing. Such a rectangle is left undrawn: a depth other
    // than the cleared one, in columns short of the row's ends, where a depth
    // surface is. The casters are then drawn into that part too, which costs
    // their fill and changes nothing the title reads. Advanced Warfare only:
    // the other titles' frames have not been looked at for such rectangles
    // with their sun shadows on, and what one of theirs means is not known.
    const auto masksDepthSurface = [&] {
#if defined(AW_TITLE)
        if (call.indexed || call.indexCount < 3) return false;
        const uint32_t slot = uint32_t(std::countr_zero(vertex->translation.vertexFetchPairs[0]));
        const uint32_t stride = slot < 32 ? vertex->translation.vertexFetchStride[slot] : 0;
        const uint32_t* fetch = &r.values[gpu::kConstantBaseFetch + (slot & 31) * 2];
        const uint32_t va = stride >= 3 && (fetch[0] & 3) == 3 ? kernel::FromPhysical(fetch[0] & ~3u) : 0;
        if (!va || ((fetch[1] >> 2) & 0xFFFFFF) < call.indexCount * stride) return false;
        const bool surfaceThere = std::any_of(g.targets.begin(), g.targets.end(), [&](const auto& entry) {
            return entry.first.depth && entry.first.baseTile == depthInfo.BaseTile();
        });
        if (!surfaceThere) return false;
        float left = 1e30f, right = -1e30f;
        bool cleared = true;
        for (uint32_t corner = 0; corner < call.indexCount; corner++)
        {
            uint32_t words[3];
            std::memcpy(words, guest::Base() + guest::Fold(va) + corner * stride * 4, sizeof words);
            const float x = std::bit_cast<float>(__builtin_bswap32(words[0]));
            cleared &= words[2] == 0;
            left = std::min(left, x); right = std::max(right, x);
        }
        return !cleared && left > 0.0f && right < float(surface.Pitch());
#else
        return false;
#endif
    };
    if (clearRectangles && edramMode == gpu::EdramMode::DepthOnly && masksDepthSurface())
    {
        Skip("depth written into part of a surface");
        return;
    }
    if (clearRectangles && edramMode == gpu::EdramMode::DepthOnly)
    {
        if (!BeginFrame()) { Skip("no command buffer"); return; }
        ClearAliasedDepth(depthInfo.BaseTile());
        // What the rectangle leaves in the tiles, for a colour surface that
        // lives in them (ClearAliasedColour). The depth is the rectangle's
        // own: D3D's shader for it passes the position through, three floats
        // at the start of each vertex.
        const gpu::StencilRefMask stencil{ r[gpu::RB_STENCILREFMASK] };
        const uint32_t slot = uint32_t(std::countr_zero(vertex->translation.vertexFetchPairs[0]));
        const uint32_t stride = slot < 32 ? vertex->translation.vertexFetchStride[slot] : 0;
        const uint32_t* fetch = &r.values[gpu::kConstantBaseFetch + (slot & 31) * 2];
        const uint32_t va = stride >= 3 && (fetch[0] & 3) == 3 ? kernel::FromPhysical(fetch[0] & ~3u) : 0;
        if (va && call.indexCount == 3 && !call.indexed && depthInfo.Format() == 0 &&
            ((fetch[1] >> 2) & 0xFFFFFF) >= 3 * stride &&
            depthState.StencilEnable() && depthState.StencilFunc() == 7 &&
            depthState.StencilZPass() == 2 && stencil.WriteMask() == 0xFF)
        {
            float left = 1e30f, top = 1e30f, right = -1e30f, bottom = -1e30f, z = 0.0f;
            for (uint32_t corner = 0; corner < 3; corner++)
            {
                uint32_t words[3];
                std::memcpy(words, guest::Base() + guest::Fold(va) + corner * stride * 4, sizeof words);
                const float x = std::bit_cast<float>(__builtin_bswap32(words[0]));
                const float y = std::bit_cast<float>(__builtin_bswap32(words[1]));
                z = std::bit_cast<float>(__builtin_bswap32(words[2]));
                left = std::min(left, x); right = std::max(right, x);
                top = std::min(top, y); bottom = std::max(bottom, y);
            }
            if (viewportControl.ZScale()) z *= std::bit_cast<float>(r[gpu::PA_CL_VPORT_XSCALE + 4]);
            if (viewportControl.ZOffset()) z += std::bit_cast<float>(r[gpu::PA_CL_VPORT_XSCALE + 5]);
            // The rectangle is from the surface's first sample; how far it
            // reaches is the part of a colour image there that it clears.
            const uint32_t samples = uint32_t(surface.MsaaSamples());
            const vk::aliased::Reach reach =
                vk::aliased::Reached(left, top, right, bottom, surface.Pitch(), samples);
            // For a run that has to settle what an edge on half a pixel means
            // (aliased_clear.h): the edges as the title sends them, the
            // register with its pixel centre, and what the scene is drawn as.
            if (diag::kOn && TracePasses() && DiagnoseHere() && g.passFrames <= TracePasses())
                LOGK("clear rectangle: %.3f,%.3f to %.3f,%.3f at depth %.6f, surface %u wide %ux at tile %u,"
                     " %ux%u samples, vertex control %08X, scene %ux%u drawn %ux%u",
                     left, top, right, bottom, z, surface.Pitch(), 1u << samples, depthInfo.BaseTile(),
                     reach.across, reach.down, r[gpu::PA_SU_VTX_CNTL], g.scene.width, g.scene.height,
                     g.scene.drawnWidth, g.scene.drawnHeight);
            if (reach.across && reach.down)
            {
                const uint32_t depth = uint32_t(std::lround(double(std::clamp(z, 0.0f, 1.0f)) * 0xFFFFFF));
                ClearAliasedColour(depthInfo.BaseTile(), vk::aliased::TilesPerRow(surface.Pitch(), samples),
                                   reach.across, reach.down, depth << 8 | stencil.Reference());
            }
        }
        Skip("EDRAM depth clear");
        return;
    }

    // The colour-and-depth form comes in pairs that describe one row of EDRAM
    // two ways: the bulk of it as a surface half as wide with twice the sample
    // count, the columns left over at the surface's own count, because a tile
    // is eighty samples wide and a surface is not a whole number of tiles. On
    // the console the pair covers the row exactly once.
    //
    // A target here is an image per sample count, so the wide half would land
    // in an image nothing else draws into, and the world surface would be
    // cleared over the sixty-four columns the other half names and nowhere
    // else. Both halves span the same row of EDRAM, and the rectangle carries
    // clip coordinates its own shader normalised by its own pitch, so drawing
    // it into the surface the world uses, with that surface's viewport, puts it
    // over exactly the columns it names on the hardware. That surface is the
    // one with the *lowest* sample count: the idiom doubles the count to halve
    // the pitch.
    uint32_t usePitch = surface.Pitch();
    uint32_t useSamples = surface.MsaaSamples();
    if (clearRectangles)
    {
        const uint32_t row = surface.Pitch() << surface.MsaaSamples();
        const uint32_t format = uint32_t(ColourFormatFor(colour.Format()));
        for (const auto& [key, target] : g.targets)
            if (!key.depth && key.baseTile == colour.BaseTile() && key.format == format &&
                key.samples < useSamples && (key.pitch << key.samples) == row &&
                key.scale == PassScale(r[gpu::RB_DEPTH_INFO], key.samples))
            {
                usePitch = key.pitch;
                useSamples = key.samples;
            }
    }

    // A surface has a pitch but no height: how tall it is only shows in the region
    // the draws cover. Clamped, because a scissor left at its reset value asks for
    // a target taller than any display.
#if defined(MW2_ANDROID) || defined(__ANDROID__)
    // A phone's memory: half the desktop's limit each way, and never taller
    // than the rows of EDRAM left below the surface's base tile.
    const uint32_t maxTiles = (2048u > colour.BaseTile()) ? (2048u - colour.BaseTile()) : 0u;
    const uint32_t tilesPerRow = (usePitch + 79u) / 80u;
    const uint32_t maxEdramLines = tilesPerRow ? ((maxTiles / tilesPerRow) * 16u) : 2048u;
    const uint32_t maxWidth = 2048u;
    const uint32_t maxHeight = std::min(2048u, std::max(32u, maxEdramLines));
#else
    const uint32_t maxWidth = 4096u, maxHeight = 4096u;
#endif
    const uint32_t width = std::min(usePitch, maxWidth);
    const uint32_t asked = uint32_t(scissor.offset.y) + scissor.extent.height;
    uint32_t colourHeight = std::clamp(asked, 32u, maxHeight), depthHeight = colourHeight;

    // The shadow maps' scale or the frame's, for both targets.
    const uint32_t passScale = PassScale(r[gpu::RB_DEPTH_INFO], useSamples);
    const TargetKey colourKey{ colour.BaseTile(), usePitch, uint32_t(ColourFormatFor(colour.Format())),
                               useSamples, false, passScale };
    const TargetKey depthKey = DepthKey(depthInfo.BaseTile(), uint32_t(g.depthFormat), useSamples, passScale);
    // A scissor at its reset value says nothing of the surface's height,
    // and a draw under one is drawn into the surface as it is: as tall as
    // the draws with a scissor made it and the resolves have read of it,
    // or as its partner in this pass where it is new. Advanced Warfare
    // draws its blur passes so, rectangles in window coordinates, into a
    // surface 150 rows tall: grown to the limit, each of the eight passes a
    // frame loaded and stored two attachments of 2048 rows for them.
    if (asked > maxHeight)
    {
        const Target* const hasColour = FindTarget(colourKey);
        const Target* const hasDepth = FindTarget(depthKey);
        const auto rows = [&](const Target* target) {
            return std::clamp(std::max(target->height, target->rowsRead), 32u, maxHeight);
        };
        if (hasColour) colourHeight = rows(hasColour);
        if (hasDepth) depthHeight = rows(hasDepth);
        if (hasColour && !hasDepth) depthHeight = colourHeight;
        if (hasDepth && !hasColour) colourHeight = depthHeight;
    }
    // A shadow map's surface is as tall as the title made it. The title also
    // draws a stencil rectangle into it in depth-only mode with the scissor
    // at its 8192 reset value, which would make it 4096 tall: at the shadow
    // maps' scale, twice the memory for rows nothing reads.
    if (passScale != g.scale)
    {
        colourHeight = std::min(colourHeight, shadows::SurfaceHeight());
        depthHeight = std::min(depthHeight, shadows::SurfaceHeight());
    }

    gpu::detail::SetCurrentDrawStage("Draw_EnsureTarget");
    Target* colourTarget = EnsureTarget(colourKey, width, colourHeight, colour.Format());
    Target* depthTarget = EnsureTarget(depthKey, width, depthHeight, depthInfo.Format());
    if (!colourTarget || !depthTarget) return;

    if (!BeginFrame()) { Skip("no command buffer"); return; }

    // Both keys carry the surface's sample count, so the two agree unless a
    // depth image made under another count is reused; a framebuffer cannot mix
    // them.
    if (colourTarget->samples != depthTarget->samples) { Skip("sample counts differ"); return; }
    // The title's scene draws into its frame go into an image aside, at the
    // size the scene was drawn at (renderer_postscene.cpp, MW2_POST_SCENE);
    // the pass's size in the title's pixels stays the frame's.
    Target* const framePart = PostSceneTarget(r, colourKey, *colourTarget, edramMode, pixel->translation, scissor);
    const uint32_t frameWidth = std::min(colourTarget->width, depthTarget->width);
    const uint32_t frameHeight = std::min(colourTarget->height, depthTarget->height);
    if (framePart) colourTarget = framePart;
    const uint32_t passWidth = std::min(colourTarget->width, depthTarget->width);
    const uint32_t passHeight = std::min(colourTarget->height, depthTarget->height);
    // A surface of the scene's is drawn in this frame's part of it
    // (renderer_scene.cpp), its depth with it: single-sampled ones that a
    // resolve can stretch out of, at the title's own size.
    const bool ofScene = g.scene.on && usePitch == g.scene.pitch && passScale == 1 &&
                         colourTarget->samples == VK_SAMPLE_COUNT_1_BIT && colourTarget->stretches &&
                         depthTarget->stretches;
    colourTarget->drawnWidth = depthTarget->drawnWidth = ofScene ? g.scene.drawnWidth : 0;
    colourTarget->drawnHeight = depthTarget->drawnHeight = ofScene ? g.scene.drawnHeight : 0;
    // A surface whose image went to its last resolve's copy has its contents
    // copied back for a draw that writes its colour, not for the title's draws
    // without a colour mask at the head of a frame (ExchangeImages).
    const bool writesColour = r[gpu::RB_COLOR_MASK] & 0xF;
    if (colourTarget->view != g.currentColour || depthTarget->view != g.currentDepth ||
        (writesColour && colourTarget->lent))
    {
        gpu::detail::SetCurrentDrawStage("Draw_BeginRendering");
        if (diag::kOn && TracePasses() && DiagnoseHere() && g.passFrames <= TracePasses())
            LOGK("pass: %ux%u colour at tile %u, %ux drawn %ux, mask %08X, depth %08X, mode %u,"
                 " scissor %d,%d %ux%u, after %llu draws; depth tile %u %ux, %llu draws,"
                 " cleared %s",
                 colourTarget->width, colourTarget->height, colour.BaseTile(),
                 1u << surface.MsaaSamples(), unsigned(colourTarget->samples), r[gpu::RB_COLOR_MASK],
                 r[gpu::RB_DEPTHCONTROL], unsigned(edramMode),
                 scissor.offset.x, scissor.offset.y, scissor.extent.width,
                 scissor.extent.height, (unsigned long long)g.drawsRecorded,
                 depthInfo.BaseTile(), unsigned(depthTarget->samples),
                 (unsigned long long)depthTarget->draws,
                 depthTarget->depthClearedIn == g.frames ? "this frame" : "not this frame");
        // What the title's next clear of this depth target has to clear: before
        // December 2026 whatever a pass had been opened on; with MW2_CHIP_CUTS
        // what a draw that can write depth or stencil has been drawn into
        // (below), since a pass loads and stores and writes nothing itself.
        if (!gpu::chip_cuts::Depth()) depthTarget->depthEmpty = false;
        depthTarget->depthOpened = true;
        BeginRendering(*colourTarget, *depthTarget, passWidth, passHeight, writesColour);
    }
    else if (g.passUnsure) ResumeRendering();
    // The pass's size in the title's pixels, which its scissor and a draw
    // in window coordinates are in: the frame's for a draw in the frame's
    // scene part.
    const uint32_t titleWidth = framePart ? frameWidth : g.currentWidth;
    const uint32_t titleHeight = framePart ? frameHeight : g.currentHeight;

    if (Timing())
        g.setupNanoseconds += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - setupFrom).count());

    // MW2_VIEW_CULL: a draw with every vertex beyond one plane of the view
    // rasterises nothing. It is left out here, with its pass open as it
    // would be and before anything of it is copied.
    if (ViewCulled(r, call, scissor))
    {
        Skip("every vertex outside the view (MW2_VIEW_CULL)");
        return;
    }

    // Before the constants, because the highest index in the run is what says how
    // much of the vertex buffer the fetch constants have to bring across.
    DrawPlace place;
    uint32_t lowestVertex = 0;
    uint32_t highestVertex = call.indexCount ? call.indexCount - 1 : 0;
    // The draw's indices as an earlier frame of the slot kept them
    // (MW2_INDEX_CACHE): its own entry of the table, as a draw without
    // indices has, and nothing written to the index stream.
    CachedIndices kept{};
    bool keptIndices = false;
    if (call.indexed)
    {
        if (!call.indexAddress || !call.indexCount) { Skip("indexed draw with no indices"); return; }
        Stopwatch indices(g.indexNanoseconds);
        keptIndices = !call.index32 && !g.drawRecord && IndicesKept(call.indexAddress, call.indexCount, kept);
        if (keptIndices)
        {
            lowestVertex = kept.lowest;
            highestVertex = kept.highest;
            place = PlaceInTable(0, 0);
        }
        else
            place = WriteIndices(call.indexAddress, call.indexCount, call.index32,
                                 lowestVertex, highestVertex);
        if (place.refused == kArenaFull) { full = true; return; }
        if (place.refused) { Skip(place.refused); return; }
    }

    // Three vertices a rectangle, and the fourth corner is written into the arena
    // beside them: without it a clear covers the triangle it names and the rest of
    // the surface keeps what earlier frames left there.
    const uint32_t rectangles =
        (call.primitive == 8 && !call.indexed) ? call.indexCount / 3 : 0;
    if (call.primitive == 8 && !rectangles) { Skip("rectangle list this pass cannot expand"); return; }

    const ConstantOffsets constants =
        [&] { Stopwatch watch(g.constantsNanoseconds);
              return WriteConstants(r, vertex->translation, pixel->translation,
                                    lowestVertex, highestVertex, rectangles); }();
    if (!constants.ok) { full = true; return; }
    // From here to the first command recorded: the pipeline key, the texture
    // handles and the viewport.
    const auto stateFrom = Timing() ? std::chrono::steady_clock::now()
                                    : std::chrono::steady_clock::time_point{};

    // A rectangle list's indices are made here, and a draw without indices
    // counts its vertices from its own first entry of the draw table.
    if (!call.indexed)
    {
        place = rectangles ? WriteRectangleIndices(rectangles) : PlaceInTable(highestVertex, 0);
        if (place.refused == kArenaFull) { full = true; return; }
        if (place.refused) { Skip(place.refused); return; }
    }

    // MW2_TRACE_SHADER_VERTS=<hex> dumps what a draw actually hands the GPU: the
    // fetch constants after rewriting, the vertices they name, and the first
    // float constants. A sprite the title projects on the CPU carries its clip
    // positions in the vertex data itself, so "why is this quad a fifth of the
    // screen" is answered here, without a capture.
    const bool named = diag::kOn && TracedShaders().Names(call.vertexHash, call.pixelHash);
    if (named) g.vertsMatched++;
    if (named && DiagnoseHere() && g.vertsTraced < 24)
    {
        g.vertsTraced++;
        const auto viewportTerm = [&](uint32_t i) {
            return std::bit_cast<float>(r[gpu::PA_CL_VPORT_XSCALE + i]);
        };
        LOGK("verts: colour tile %u %ux %ux%u, depth tile %u, mask %08X, mode %u,"
             " depthcontrol %08X, %u rectangle(s), viewport scale/offset"
             " x %.1f/%.1f y %.1f/%.1f z %.4f/%.4f, scissor %d,%d %ux%u",
             colour.BaseTile(), 1u << surface.MsaaSamples(),
             colourTarget->width, colourTarget->height, depthInfo.BaseTile(),
             r[gpu::RB_COLOR_MASK], unsigned(edramMode), r[gpu::RB_DEPTHCONTROL],
             rectangles, viewportTerm(0), viewportTerm(1), viewportTerm(2), viewportTerm(3),
             viewportTerm(4), viewportTerm(5),
             scissor.offset.x, scissor.offset.y, scissor.extent.width, scissor.extent.height);
        if (g.vertsTraced == 1)
            LOGK("verts: the shader itself: %s",
                 shader::Describe(vertex->translation).c_str());
        LOGK("verts: %016llX/%016llX primitive %u, %u %sindices, vertices %u..%u",
             (unsigned long long)call.vertexHash, (unsigned long long)call.pixelHash,
             call.primitive, call.indexCount, call.indexed ? "" : "auto ",
             lowestVertex, highestVertex);
        const uint32_t window = std::min(gpu::ConstantWindow{ r[gpu::SQ_VS_CONST] }.Base(), 256u);
        const float* c = reinterpret_cast<const float*>(&r.values[gpu::kConstantBaseAlu + window * 4]);
        for (uint32_t row = 0; row < 8; row++)
            LOGK("verts:   c%-2u %9.4f %9.4f %9.4f %9.4f", row,
                 c[row * 4], c[row * 4 + 1], c[row * 4 + 2], c[row * 4 + 3]);
        const uint32_t* fetch = reinterpret_cast<const uint32_t*>(ArenaAt(constants.fetch));
        for (uint32_t slot = 0; slot < 96; slot++)
        {
            // The arena holds only the pairs the programs read (WriteConstants).
            const uint32_t read = vertex->translation.fetchPairsRead[slot / 32] |
                                  pixel->translation.fetchPairsRead[slot / 32];
            if (!(read & (1u << (slot % 32)))) continue;
            const uint32_t* entry = fetch + slot * 4;
            if ((entry[0] & 3) != 3 || !entry[1]) continue;
            const uint32_t stride = vertex->translation.vertexFetchStride[slot];
            LOGK("verts:   fetch slot %u: arena %08X, %u dwords declared, stride %u",
                 slot, entry[0] & ~3u, (entry[1] >> 2) & 0xFFFFFF, stride);
            if (!stride || stride > 32) continue;
            // Past highestVertex by the rectangle count: the fourth corner of
            // each rectangle is written after the vertices the title gave.
            const uint32_t last = highestVertex + rectangles;
            for (uint32_t v = lowestVertex; v <= last && v < lowestVertex + 8; v++)
            {
                const uint32_t at = (entry[0] & ~3u) + v * stride * 4;
                if (at + stride * 4 > g.arenaBytes) break;
                // Hex as well as float: several of a vertex's dwords are packed
                // attributes, which read as floats are nonsense. The copy holds
                // the guest's big-endian bytes, or the host's where the
                // renderer exchanges them (shader::VertexOrder).
                const uint32_t* u = reinterpret_cast<const uint32_t*>(ArenaAt(at));
                char line[512];
                int n = std::snprintf(line, sizeof line, "verts:     v%-3u", v);
                for (uint32_t w = 0; w < stride && w < 8; w++)
                    n += std::snprintf(line + n, sizeof line - n, " %08X", u[w]);
                n += std::snprintf(line + n, sizeof line - n, "  |");
                for (uint32_t w = 0; w < stride && w < 4; w++)
                    n += std::snprintf(line + n, sizeof line - n, " %11.4f",
                                       std::bit_cast<float>(vk::pipeline::HostOrderVertices()
                                                                ? u[w] : __builtin_bswap32(u[w])));
                LOGK("%s", line);
            }
        }
    }

    if constexpr (diag::kOn)
    {
        if (!OnlyShaders().hashes.empty() && !OnlyShaders().Names(call.vertexHash, call.pixelHash))
        { Skip("not the shader asked for"); return; }
        if (SkipShaders().Names(call.vertexHash, call.pixelHash))
        { Skip("the shader asked to be skipped"); return; }
    }

    PipelineKey key;
    key.vertexShader = call.vertexHash;
    key.pixelShader = depthOnly ? NoPixelHash() : call.pixelHash;
    key.colourFormat = uint32_t(colourTarget->format);
    key.depthFormat = uint32_t(depthTarget->format);
    key.topology = uint32_t(topology);
    // A shader writing nothing and a depth test rejecting everything leave the
    // same surface behind; MW2_NO_DEPTH_TEST tells them apart in one run.
    static const bool noDepth = diag::Flag("MW2_NO_DEPTH_TEST");
    // The depth and stencil tests and the culling are set per draw (below),
    // not built into the pipeline.
    const uint32_t depthControl = noDepth ? 0 : r[gpu::RB_DEPTHCONTROL];
    // The depth target holds something else than its clear's zero once a draw
    // can write it: depth with the test and the write on (without the test
    // nothing is written), stencil whenever its test is on.
    if (depthTarget->depthEmpty)
    {
        const gpu::DepthControl tests{ depthControl };
        if (tests.StencilEnable() || (tests.ZEnable() && tests.ZWrite())) depthTarget->depthEmpty = false;
    }
    const uint32_t modeCntl = r[gpu::PA_SU_SC_MODE_CNTL];
    // One colour target, so four bits of the mask; and with none of them
    // set the blend says nothing, so such a draw's pipeline is made with
    // one blend (the title's prepass shaders came with two).
    key.colourMask = depthOnly ? 0 : r[gpu::RB_COLOR_MASK] & 0xF;
    const bool noColour = DepthOnlyPipelines() && !key.colourMask;
    key.blendControl = noColour ? kPassThroughBlend : r[gpu::RB_BLENDCONTROL0];
    key.samples = colourTarget->samples;
    // A draw with the alpha test off takes its pixel shader in the form with
    // the test specialised away, where there is one: a shader that cannot
    // discard, so the GPU tests depth before running it instead of after,
    // which it has to for one that may wherever the draw writes depth.
    {
        const gpu::ColorControl control{ r[gpu::RB_COLORCONTROL] };
        const bool alphaTestOff = !(control.AlphaTest() && control.AlphaFunc() != 7) ||
                                  edramMode == gpu::EdramMode::DepthOnly;
        if (!depthOnly && alphaTestOff && !g_earlyZHeld && vk::shaders::AlphaTestVariants() &&
            pixel->translation.OnlyAlphaTestDiscards() && (!pixel->library || pixel->noAlphaTestLibrary))
            key.noAlphaTest = 1;
    }
    if (vk::pipeline::LegacyMode())
    {
        key.depthControl = depthControl;
        key.modeCntl = modeCntl;
    }
    gpu::detail::SetCurrentDrawStage("Draw_EnsurePipeline");
    bool newPipeline = false;
    VkPipeline built = VK_NULL_HANDLE;
    // MW2_ASYNC_PIPELINES: a draw whose pipeline is not built yet is skipped
    // while the workers compile it (PipelineWhenReady). A pair with
    // libraries is linked here all the same: that takes well under a
    // millisecond, and loses no draw. So is a draw that writes no colour
    // built here, its own pixel shader's or not: what it leaves out is not
    // a surface that comes late but the shadows of a frame, or everything
    // drawn against its depth, and its pipelines are a few in a map.
    //
    // The skip leaves nothing behind for the draws after it. No command was
    // queued and nothing in g.bound was touched, so the next draw sets what
    // it would have set anyway; and the indices this draw wrote lie between
    // bound.runEnd and the next draw's, so the next cannot join the run
    // before as though it followed it.
    if (AsyncPipelines() && !noColour && !(vertex->library && pixel->library))
    {
        bool compiling = false;
        {
            Stopwatch watch(g.pipelineNanoseconds);
            built = PipelineWhenReady(key, depthControl, modeCntl, compiling);
        }
        if (compiling)
        {
            if (!key.colourMask || edramMode == gpu::EdramMode::DepthOnly) g.depthDrawsAwaitingPipelines++;
            Skip("pipeline compiling in the background");
            return;
        }
    }
    else
    {
        Stopwatch watch(g.pipelineNanoseconds);
        // MW2_LEAN_VS: the modules in their forms once that pipeline's
        // optimised link is there; the ones that fit everything until then.
        if (forms)
        {
            PipelineKey formed = key;
            formed.forms = forms;
            built = FormPipeline(formed, *formedVertex, *formedPixel, call.indexCount);
            if (!built) forms = 0;
        }
        if (!built) built = EnsurePipeline(key, *vertex, *pixel, &newPipeline);
    }
    if (!built) { Skip("pipeline rejected"); return; }
    if (newPipeline && ShaderCachePath())
        RecordPipeline({ key.vertexShader, key.pixelShader,
                         uint32_t(colourTarget->format), uint32_t(depthTarget->format),
                         key.topology, depthControl, key.blendControl,
                         key.colourMask, modeCntl, key.samples });

    // The draw's record (bindings.h), filled from here on and written into
    // the arena just before the draw, as far as the highest slot sampled.
    // The vertex shader's texture words are there only when it samples a
    // texture.
    const uint32_t pixelTextures = pixel->translation.textureMask;
    const uint32_t vertexTextures = vertex->translation.textureMask;
    const bool pixelTexels = vk::pipeline::PixelTexels();
    // Where the pixel shader's slots end: its words, or its texels.
    const uint32_t pixelWords =
        pixelTexels ? bindings::kRecordPixelTexels + 4 * pixel->translation.textureTexels
                    : bindings::kRecordTextures + (pixelTextures ? 32 - uint32_t(std::countl_zero(pixelTextures)) : 0);
    const uint32_t recordWords =
        vertexTextures ? (pixelTexels ? bindings::kRecordTexelVertexTextures : bindings::kRecordVertexTextures) +
                             32 - uint32_t(std::countl_zero(vertexTextures))
                       : pixelWords;
    uint32_t values[bindings::kRecordMostWords];
    std::memset(values, 0, recordWords * 4);
    uint32_t scaledSlots[2]{};
    gpu::detail::SetCurrentDrawStage("Draw_TexturesFor");
    TexturesFor(r, vertex->translation, pixel->translation, values, scaledSlots);

    VkViewport viewport{};
    ViewportOf(r, scissor, viewport);

    if (scissor.offset.x < 0)
    {
        if (int32_t(scissor.extent.width) + scissor.offset.x <= 0) { Skip("scissor off-screen"); return; }
        scissor.extent.width = uint32_t(int32_t(scissor.extent.width) + scissor.offset.x);
        scissor.offset.x = 0;
    }
    if (scissor.offset.y < 0)
    {
        if (int32_t(scissor.extent.height) + scissor.offset.y <= 0) { Skip("scissor off-screen"); return; }
        scissor.extent.height = uint32_t(int32_t(scissor.extent.height) + scissor.offset.y);
        scissor.offset.y = 0;
    }
    if (uint32_t(scissor.offset.x) >= titleWidth || uint32_t(scissor.offset.y) >= titleHeight)
    { Skip("scissor outside target"); return; }

    scissor.extent.width = std::min(scissor.extent.width,
                                    titleWidth - uint32_t(scissor.offset.x));
    scissor.extent.height = std::min(scissor.extent.height,
                                     titleHeight - uint32_t(scissor.offset.y));
    if (!scissor.extent.width || !scissor.extent.height) { Skip("empty scissor"); return; }

    State::Bound& bound = g.bound;
    DrawOp op;

    // Window coordinates to clip space, which the translated vertex epilogue
    // applies from these four floats. The identity for every ordinary draw.
    //
    // When PA_CL_VTE_CNTL switches the X and Y scale terms off, the program has
    // emitted window coordinates itself and the hardware writes them through
    // unchanged. Vulkan clips against w first, so a vertex at window x = 960 with
    // w = 1 would be thrown out and the primitive with it -- which is how MW2's
    // EDRAM clears came to clear nothing.
    //
    // x is normalised by the pitch the *title* named rather than by the surface
    // this draw may have been redirected to, so the wide half of a clear pair --
    // half the pitch at twice the sample count -- still lands over the EDRAM it
    // names. y and the viewport share the target's height, which makes y an
    // identity.
    {
        float ndc[4] = { 1.0f, 1.0f, 0.0f, 0.0f };
        if (!viewportControl.XScale() && !viewportControl.YScale() &&
            titleWidth && titleHeight)
        {
            ndc[0] = 2.0f / float(surface.Pitch());
            ndc[1] = 2.0f / float(titleHeight);
            ndc[2] = -1.0f;
            ndc[3] = -1.0f;
            viewport.x = 0.0f;
            viewport.y = 0.0f;
            viewport.width = float(titleWidth);
            viewport.height = float(titleHeight);
        }
        std::memcpy(values + bindings::kRecordNdc, ndc, sizeof ndc);
    }

    if (g.scale > 1 || g.shadowScale > 1)
    {
        const struct { uint32_t slots[2]; float factors[2]; } scaled{
            { scaledSlots[0], scaledSlots[1] },
            { 1.0f / float(g.scale), 1.0f / float(g.shadowScale) } };
        std::memcpy(values + bindings::kRecordScaled, &scaled, sizeof scaled);
    }

    // In dwords, in the order bindings.h numbers the blocks.
    const uint32_t offsets[bindings::kConstantBlocks] = {
        constants.vertexFloats / 4, constants.fetch / 4, constants.booleans / 4, constants.loops / 4,
        constants.pixelFloats / 4 };
    std::memcpy(values + bindings::kRecordOffsets, offsets, sizeof offsets);

    // The alpha test. Vulkan has no fixed-function form, so the translated pixel
    // shader does the comparison and these are what it compares with; `always`
    // when the title has the test off, which the shader's mask makes free.
    //
    // Also `always` in depth-only mode, where the console does not run the pixel
    // shader at all (Xenia's reading too), so nothing it computes can discard.
    // The sun shadow casters depend on it: their technique has no pixel shader,
    // for which D3D9 loads nothing, and the draws run under whatever shader the
    // command stream loaded last.
    {
        const bool pixelShaderRuns = edramMode != gpu::EdramMode::DepthOnly;
        const gpu::ColorControl control{ r[gpu::RB_COLORCONTROL] };
        // Two to the power of the target's exponent bias, built by moving the
        // exponent of 1.0f rather than by calling powf on the draw path.
        const int32_t bias = std::clamp(colour.ExpBias(), -31, 31);
        const float scale = std::bit_cast<float>(uint32_t(0x3F800000) + (bias << 23));
        const bool gammaTarget = colour.Format() == 1;
        struct { uint32_t function; float reference; float scale; uint32_t gamma; } test{
            (control.AlphaTest() && pixelShaderRuns) ? control.AlphaFunc() : 7u,
            std::bit_cast<float>(r[gpu::RB_ALPHA_REF]),
            scale,
            gammaTarget ? 1u : 0u };
        std::memcpy(values + bindings::kRecordPixel, &test, sizeof test);
    }

    // The record. Draws come in runs with the same state, and a run shares
    // one.
    bool pixelStateChanged = false;
    {
        const uint32_t words = recordWords;
        if (CountingPrimitives())
            pixelStateChanged = !bound.recordValid ||
                std::memcmp(bound.record + bindings::kRecordPixel, values + bindings::kRecordPixel, 16) ||
                std::memcmp(bound.record + bindings::kRecordTextures, values + bindings::kRecordTextures,
                            (pixelWords - bindings::kRecordTextures) * 4);
        if (!bound.recordValid || bound.recordWords != words ||
            std::memcmp(bound.record, values, words * 4))
        {
            const uint32_t at = Allocate(words * 4, kArenaConstants);
            if (at == UINT32_MAX) { full = true; return; }
            std::memcpy(ArenaAt(at), values, words * 4);
            std::memcpy(bound.record, values, words * 4);
            bound.recordWords = words;
            bound.recordAt = at / 4;
            bound.recordValid = true;
        }
        WriteDrawTable(place, bound.recordAt, vertex->translation);
    }

    if (Timing())
        g.stateNanoseconds += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - stateFrom).count());

    Stopwatch record(g.recordNanoseconds);
    if (bound.pipeline != built)
    {
        op.set |= DrawOp::kPipeline;
        op.pipeline = built;
        bound.pipeline = built;
    }

    // The title's pixels up to here, the images' from here: the part of the
    // scene this frame draws, then the pass's scale.
    if (ofScene && DrawnSmaller(*colourTarget)) ToDrawnScene(viewport, scissor);
    else if (framePart) PostSceneRewrite(viewport, scissor);
    viewport.x *= float(passScale);
    viewport.y *= float(passScale);
    viewport.width *= float(passScale);
    viewport.height *= float(passScale);
    scissor = { Scaled(scissor.offset, passScale), Scaled(scissor.extent, passScale) };
    if (g.currentWidth && g.currentHeight)
    {
        scissor.offset.x = std::max(0, scissor.offset.x);
        scissor.offset.y = std::max(0, scissor.offset.y);
        const int32_t maxX = int32_t(g.currentWidth * passScale);
        const int32_t maxY = int32_t(g.currentHeight * passScale);
        if (scissor.offset.x >= maxX || scissor.offset.y >= maxY)
        {
            scissor.offset = { 0, 0 };
            scissor.extent = { 0, 0 };
        }
        else
        {
            scissor.extent.width = std::min(scissor.extent.width, uint32_t(maxX - scissor.offset.x));
            scissor.extent.height = std::min(scissor.extent.height, uint32_t(maxY - scissor.offset.y));
        }
    }
    // MW2_TRACE_SHADER_VERTS: what the draw covers at most, as it is drawn.
    if (named && DiagnoseHere())
    {
        static uint32_t said = 0;
        if (said++ < 48)
            LOGK("verts: %016llX/%016llX drawn into %ux%u through viewport %.1f,%.1f %.1fx%.1f and scissor"
                 " %d,%d %ux%u: %llu pixels at most",
                 (unsigned long long)call.vertexHash, (unsigned long long)call.pixelHash,
                 colourTarget->width * colourTarget->scale, colourTarget->height * colourTarget->scale,
                 double(viewport.x), double(viewport.y), double(viewport.width), double(viewport.height),
                 scissor.offset.x, scissor.offset.y, scissor.extent.width, scissor.extent.height,
                 (unsigned long long)scissor.extent.width * scissor.extent.height);
    }

    if (!bound.viewportValid || std::memcmp(&bound.viewport, &viewport, sizeof viewport))
    {
        op.set |= DrawOp::kViewport;
        op.viewport = viewport;
        bound.viewport = viewport;
        bound.viewportValid = true;
    }

    if (!bound.scissorValid || std::memcmp(&bound.scissor, &scissor, sizeof scissor))
    {
        op.set |= DrawOp::kScissor;
        op.scissor = scissor;
        bound.scissor = scissor;
        bound.scissorValid = true;
    }

    // The guest's polygon offset is Direct3D 9's: an absolute depth offset.
    // Vulkan's constant factor counts steps of the smallest resolvable depth
    // difference instead, so the offset is converted as Xenia does it -- for a
    // float24 guest, in float24 steps (2^21 in the [0.5, 1) range) of 8
    // float32 steps each -- and the slope from 1/16 pixel units to pixels.
    {
        const gpu::ModeCntl mode{ modeCntl };
        // Triangles, fans, strips, quads and polygons; not points, lines or
        // rectangles.
        const bool polygonal = call.primitive < 16 && ((0xE0F0u >> call.primitive) & 1);
        float scale = 0.0f, offset = 0.0f;
        auto asFloat = [&](uint32_t reg) { return std::bit_cast<float>(r[reg]); };
        if (polygonal)
        {
            // Front first: it is the face that is drawn, bar shadow volumes.
            if (mode.PolyOffsetFront() && !mode.CullFront())
            {
                scale = asFloat(gpu::PA_SU_POLY_OFFSET_FRONT_SCALE);
                offset = asFloat(gpu::PA_SU_POLY_OFFSET_FRONT_OFFSET);
                if (scale)
                {
                    // To the nearest order of magnitude, as Xenia does. A
                    // title has a few scales and draws with each in a row.
                    static float s_given = 0.0f, s_rounded = 0.0f;
                    if (scale != s_given)
                    {
                        const double order = std::pow(10.0, std::floor(std::log10(std::fabs(scale))));
                        s_given = scale;
                        s_rounded = float(std::round(scale / order) * order);
                    }
                    scale = s_rounded;
                }
            }
            if (mode.PolyOffsetBack() && !mode.CullBack() && !scale && !offset)
            {
                scale = asFloat(gpu::PA_SU_POLY_OFFSET_BACK_SCALE);
                offset = asFloat(gpu::PA_SU_POLY_OFFSET_BACK_OFFSET);
            }
        }
        else if (mode.PolyOffsetPara())
        {
            scale = asFloat(gpu::PA_SU_POLY_OFFSET_FRONT_SCALE);
            offset = asFloat(gpu::PA_SU_POLY_OFFSET_FRONT_OFFSET);
        }
        const float bias[2] = {
            offset * (depthInfo.Format() ? float(1u << 24) : float((1u << 24) - 1)),
            // A slope is depth per pixel, and the images' pixels are smaller
            // than the title's.
            scale * (1.0f / 16.0f) * float(passScale),
        };
        if (!bound.depthBiasValid || std::memcmp(bound.depthBias, bias, sizeof bias))
        {
            op.set |= DrawOp::kDepthBias;
            std::memcpy(op.depthBias, bias, sizeof bias);
            std::memcpy(bound.depthBias, bias, sizeof bias);
            bound.depthBiasValid = true;
        }
    }

    // Culling and winding, and the depth and stencil tests: dynamic state, so
    // one pipeline serves every combination the title draws a pair of shaders
    // with, and a shader compiled on its own fits them all.
    if (!bound.facesValid || bound.modeCntl != modeCntl)
    {
        op.set |= DrawOp::kFaces;
        FacesFor(modeCntl, op.cullMode, op.frontFace);
        bound.modeCntl = modeCntl;
        bound.facesValid = true;
    }
    if (!bound.depthTestsValid || bound.depthControl != depthControl)
    {
        op.set |= DrawOp::kDepthTests;
        op.depthTests = DepthTestsFor(depthControl);
        bound.depthControl = depthControl;
        bound.depthTestsValid = true;
    }

    // The stencil reference and masks. Every pipeline declares them dynamic, so
    // they are set whether this draw tests stencil or not.
    {
        const uint32_t front = r[gpu::RB_STENCILREFMASK];
        const uint32_t stencil[2] = { front, depthState.BackfaceEnable()
                                                 ? r[gpu::RB_STENCILREFMASK_BF] : front };
        if (!bound.stencilValid || std::memcmp(bound.stencil, stencil, sizeof stencil))
        {
            op.set |= DrawOp::kStencil;
            std::memcpy(op.stencil, stencil, sizeof stencil);
            std::memcpy(bound.stencil, stencil, sizeof stencil);
            bound.stencilValid = true;
        }
    }

    // A pixel shader's float constants, where they are a uniform block: set 2
    // again, at this draw's, when a shader that reads any is given others
    // than the last. That ends the run of draws before it; on S.S.D.D. one
    // draw in thirty that would have joined does not. The same for a vertex
    // shader's window of them, which moves when one is full.
    {
        bool rebind = false;
        if (vk::pipeline::UniformPixelConstants() && bound.pixelConstants != constants.pixelFloats &&
            (pixel->translation.constantsRead || pixel->translation.addressedConstants))
        {
            bound.pixelConstants = constants.pixelFloats;
            rebind = true;
        }
        if (vk::pipeline::UniformVertexConstants() && bound.vertexWindow != g.vertexWindow &&
            g.vertexWindow != UINT32_MAX &&
            (vertex->translation.constantsRead || vertex->translation.addressedConstants))
        {
            bound.vertexWindow = g.vertexWindow;
            rebind = true;
        }
        if (rebind)
        {
            op.set |= DrawOp::kPixelConstants;
            op.memorySet = g.slots[g.slot].memorySet;
            op.pixelConstants = bound.pixelConstants == UINT32_MAX ? 0 : bound.pixelConstants;
            op.vertexWindow = bound.vertexWindow == UINT32_MAX ? 0 : bound.vertexWindow;
        }
    }

    if (call.indexed || rectangles)
    {
        // The whole arena is bound once, and each draw names where its
        // indices start: a new binding every draw made the driver emit it
        // again every draw. The index stream's chunks are the arena
        // allocator's, whose alignment keeps every offset a whole number of
        // indices. Kept indices are in a buffer of their own.
        const VkBuffer indexBuffer = keptIndices ? kept.buffer : g.arena;
        const VkIndexType indexType = keptIndices ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
        if (bound.indexBuffer != indexBuffer || bound.indexType != indexType)
        {
            op.set |= DrawOp::kIndexBuffer;
            op.indexBuffer = indexBuffer;
            op.indexType = indexType;
            bound.indexBuffer = indexBuffer;
            bound.indexType = indexType;
        }
        op.set |= DrawOp::kIndexed;
        op.count = rectangles ? rectangles * 6 : call.indexCount;
        if (keptIndices)
        {
            // Its own entry is its base vertex, so it is a hardware draw
            // of its own, and none runs on from it.
            op.firstIndex = kept.first;
            op.table = place.table + place.slot * TableWords();
            op.joins = false;
            bound.runEnd = UINT32_MAX;
        }
        else
        {
            // The index buffer is the whole arena, so its offsets are whole-buffer ones.
            op.firstIndex = (g.arenaBase + place.indices) / 4;
            op.table = place.table;
            // One hardware draw with the draw before (DrawOp): it changes no
            // state, and its indices follow that draw's, for the same table. A
            // draw skipped between the two after its indices were written left
            // a gap, and a new command buffer has every state to set.
            op.joins = MergingDraws() && !(op.set & ~uint32_t(DrawOp::kIndexed)) &&
                       bound.runEnd == op.firstIndex && bound.runTable == op.table;
            // Only a list of whole primitives can be run on from: a strip or a
            // fan would go on into the next draw's vertices, and a list cut
            // short would take its last corners from them.
            const uint32_t corners = topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ? 3
                                   : topology == VK_PRIMITIVE_TOPOLOGY_LINE_LIST ? 2
                                   : topology == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? 1 : 0;
            bound.runEnd = corners && op.count % corners == 0 ? op.firstIndex + op.count : UINT32_MAX;
            bound.runTable = op.table;
        }
    }
    else
    {
        op.count = call.indexCount;
        op.table = place.table + place.slot * TableWords();
        bound.runEnd = UINT32_MAX;
    }
    if (vk::pipeline::ShaderStats()) NoteVertexWeight(call.vertexHash, vertex->translation, op.count);
    if (CountingPrimitives())
        NotePrimitives(topology, op.count, modeCntl, edramMode == gpu::EdramMode::DepthOnly, op.joins,
                       pixelStateChanged);
    {
        // Every translated pixel shader that writes colour 0 carries the alpha
        // test's discard, unless the draw has it specialised away.
        const shader::Translation& program = pixel->translation;
        const gpu::ColorControl control{ r[gpu::RB_COLORCONTROL] };
        const bool writesDepthOrStencil = (depthState.ZEnable() && depthState.ZWrite()) || depthState.StencilEnable();
        const bool lateZ = writesDepthOrStencil && !key.noAlphaTest &&
                           ((program.colourMask & 1) || program.kills || program.writesDepth || program.writesMemory);
        const bool alphaTestOn = control.AlphaTest() && control.AlphaFunc() != 7;
        PassTimesNoteDraw(lateZ, lateZ && !alphaTestOn && !control.AlphaToMask() && !program.kills &&
                                     !program.writesDepth && !program.writesMemory);
    }
    // MW2_DRAW_REFUSE=<n>, a test in a diagnostics build: one draw in n finds
    // no memory here, with its state noted as set and its command not yet
    // queued, which is as part-made as a draw gets. vk::renderer::Draw skips
    // it, and the draws after it are to come out as they do without.
    if constexpr (diag::kOn)
    {
        static const uint64_t every = diag::Number("MW2_DRAW_REFUSE", 0);
        static uint64_t made = 0;
        if (every && ++made % every == 0) throw std::bad_alloc();
    }
    gpu::detail::SetCurrentDrawStage("Draw_Record");
    PassTimesDraw(call.vertexHash, forms, depthOnly, op.count, highestVertex - lowestVertex + 1,
                  DrawWhat{ uint64_t(call.pixelHash), uint32_t(call.primitive),
                            call.indexed ? (call.index32 ? 32u : 16u) : 0u, keptIndices,
                            uint32_t(depthControl), uint32_t(key.blendControl), uint32_t(modeCntl) });
    vk::record::Joining(op);
    if (framePart) PostSceneDrew(call.pixelHash);
    colourTarget->draws++;
    // The depth target too, so a dump can tell a depth buffer some pass is
    // testing against from one no pass has ever bound.
    depthTarget->draws++;
    if (edramMode == gpu::EdramMode::ColorDepth && key.colourMask &&
        !colourTarget->colourDrawsThisFrame++)
        colourTarget->framesWithColour++;
    g.drawsRecorded++;
    g.segmentDraws = true;
    gpu::detail::SetCurrentDrawStage("idle");
}

void vk::renderer::Draw(const gpu::RegisterFile& r, const DrawCall& call)
{
    struct StageScope
    {
        StageScope() { gpu::detail::SetCurrentDrawStage("Draw_Start"); }
        ~StageScope() { gpu::detail::SetCurrentDrawStage("Draw_Idle"); }
    } stageScope;

    Stopwatch watch(g.drawNanoseconds);
    if (!g.device) return;
    // A flash hunt's record of this draw, open until it returns however it does.
    if constexpr (diag::kOn)
        g.drawRecord = BeginDrawRecord(r, call.vertexHash, call.pixelHash, call.primitive,
                                       call.indexCount, call.indexed ? call.indexAddress : 0);
    struct CloseRecord {
        ~CloseRecord() {
            g.drawRecord = nullptr;
            gpu::detail::SetCurrentDrawStage("idle");
        }
    } closeRecord;
    g.draws++;
    // MW2_DRAW_LIMIT=<n>, a diagnostics build: a frame's draws after its n-th
    // are counted and dropped, and the picture with them. What the title's
    // own threads allow when the ring consumer has less to do; set above a
    // menu's draws, the menus stay whole.
    if constexpr (diag::kOn)
    {
        static const uint64_t limit = diag::Number("MW2_DRAW_LIMIT");
        if (limit)
        {
            static uint64_t frame = 0, inFrame = 0;
            if (frame != g.frames) { frame = g.frames; inFrame = 0; }
            if (++inFrame > limit) return;
        }
    }

    // A draw the slot's share has no room for is not dropped: what the frame
    // has recorded so far is submitted and the draw made again in the next
    // slot, whose share is empty but for the vertex data it keeps. A frame
    // that copies more than a share holds -- Team Player's, 116 MB of vertex
    // windows in a frame whose slot keeps none of them yet, of a 128 MB
    // share -- is then two submissions, where it was a frame with a few
    // thousand draws missing: the far buildings.
    //
    // What a slot keeps stays when its frame's own copies run out of room:
    // letting it go made the next frames copy all of it again, and run out
    // again. It goes only where it alone leaves a draw no room, in a share
    // the draw is the first to copy into; so a draw is skipped only when a
    // share with nothing kept cannot hold it either.
    //
    // A draw that finds no memory for something of its own -- a pipeline, a
    // copy, a texture's bytes -- is skipped rather than ending the game: on
    // the Switch the heap is the guest's, the driver's and this runtime's at
    // once, and an uncaught std::bad_alloc on this thread was a match's end
    // (2 Dec). The commands recorded before it stay whole. What the draw had
    // part-made when it stopped is not relied on: the state it may have
    // noted as set without the command that sets it is set again by the
    // next draw, as after a segment's boundary (CloseSegment), and the
    // slot's kept vertex ranges -- two lists, which an insert into one and
    // not the other leaves a range apart (KeptWindow) -- are none from here
    // on and all go at the slot's next frame, as when a draw finds no room
    // beside them. The texture cache keeps its own house: an upload is
    // stored whole or not at all (UploadOne).
    for (;;)
    {
        const bool first = !g.recording || !g.arenaUsed;
        bool full = false;
        try
        {
            DrawInSlot(r, call, full);
        }
        catch (const std::bad_alloc&)
        {
            static uint64_t skipped = 0;
            if (skipped++ % 1000 == 0)
                LOGW("renderer: a draw found no memory and is skipped (%llu so far)",
                     (unsigned long long)skipped);
            g.bound = State::Bound{};
            State::Slot& slot = g.slots[g.slot];
            slot.keptStarts.clear();
            slot.kept.clear();
            slot.keptLet = State::Slot::Let::All;
            Skip("no memory (std::bad_alloc)");
            return;
        }
        if (!full) return;
        State::Slot& slot = g.slots[g.slot];
        if (first && !slot.keptBytes) { Skip(kArenaFull); return; }
        if (first) slot.keptLet = State::Slot::Let::All;
        if (!Submit()) { Skip(kArenaFull); return; }
        g.arenaSpills++;
    }
}

#endif  // MW2_HAVE_VULKAN
