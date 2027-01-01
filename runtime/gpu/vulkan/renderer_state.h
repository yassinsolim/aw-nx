#pragma once
// The renderer's state and the functions its parts share. Internal to the
// renderer_*.cpp files; everyone else goes through renderer.h.
//
//   renderer.cpp              the state, start-up and shutdown
//   renderer_draw.cpp         a draw: targets, state, bindings, the command
//   renderer_targets.cpp      EDRAM surfaces as images, passes, framebuffers, clears
//   renderer_resolve.cpp      resolves: to a texture, or the frame to the window
//   renderer_scene.cpp        the scene drawn smaller while the graphics chip is late
//   renderer_postscene.cpp    the title's scene draws into its frame, at the scene's size
//   renderer_frame.cpp        command buffers, submission, frame slots, queries
//   renderer_arena.cpp        what a draw reads copied into the frame arena
//   renderer_pipelines.cpp    shaders, pipelines and the shader cache
//   renderer_libraries.cpp    shaders compiled at load as pipeline libraries, and linking
//   renderer_diagnostics.cpp  the switches that look at a frame, and the report
#include "renderer.h"
#include "../../diagnostics.h"
#include "bindings.h"
#include "texture_cache.h"
#include "texture_answer.h"
#include "pipeline.h"
#include "recorder.h"
#include "segment_gate.h"
#include "shader_build.h"
#include "shader_translator.h"
#include "util.h"
#include "../registers.h"
#include "../texture.h"
#include "../../adaptive.h"
#include "../../env.h"
#include "../../stutters.h"
#include "../../words_hash.h"
#include "../../shadow_resolution.h"
#include "../../scene_pace.h"

#include <atomic>
#include <chrono>
#include <iterator>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <vulkan/vulkan.h>

namespace vk::renderer::detail
{
    // Per frame, reset at the resolve. A frame that runs out goes black from
    // the point it ran out, which reads as a shading bug.
#if defined(MW2_SWITCH) && !defined(MW2_SWITCH2)
    // On the Switch the arena is device memory out of the one heap the guest,
    // the driver and this runtime share, held from the start whatever it is
    // used for. AW has never been seen to copy more than 31 MB in a frame
    // (Exo Zombies) nor to keep more than 45 MB of vertex data in a slot
    // (every Switch log to 2 Dec, no slot ever full): a slot's 128 MB share
    // holds both with room to spare, and the other 128 MB of the 512 it was
    // are the heap's -- which a ten-minute match on Retreat ran out of
    // (2 Dec). MW2_ARENA_MB still asks for more.
    constexpr uint32_t kArenaWanted = 384u << 20;
#else
    constexpr uint32_t kArenaWanted = 512u << 20;
#endif
    constexpr uint32_t kArenaLeast  = 32u << 20;

    // Split, because the total only says a frame ran out of room, not on what.
    enum ArenaKind { kArenaConstants, kArenaVertices, kArenaIndices, kArenaTables, kArenaKinds };
    constexpr const char* kArenaNames[kArenaKinds] = { "constants", "vertex data", "indices",
                                                       "draw tables" };
    // The chunks of a slot's share the index and draw table streams are handed
    // out from (State::Stream): 262,144 indices and 8,192 table entries. A
    // run of merged draws ends where a chunk does, so a chunk is many runs.
    constexpr uint32_t kIndexChunk = 1u << 20;
    constexpr uint32_t kTableChunk = 64u << 10;
    // The most entries one draw table has: an index names its entry above
    // its low kTableIndexBits (bindings.h), and stays below 2^31 with this
    // many.
    constexpr uint32_t kMostTableEntries = 1u << (31 - bindings::kTableIndexBits);
    // Four rather than two: the window shows every frame, a blank each, and
    // each image is kept intact until the window has copied it out. Four let
    // the renderer run up to three frames ahead of the screen before it waits.
    constexpr uint32_t kPresentImages = 4;
    // How many submissions the GPU may be holding while the CPU records the
    // next; a frame is about six. Each needs its own share of the arena, and a
    // heavy MP submission copies 87 MB into it: at six slots the shares
    // overflowed and draws were dropped, at three they never do.
    constexpr uint32_t kFrameSlots = 3;
    // Command buffers made for a slot at the start, and again each time a
    // submission needs more segments than it has: a frame has about twenty.
    constexpr uint32_t kSegmentBuffers = 32;
    static_assert(kFrameSlots <= vk::textures::kUploadSlots, "a slot's uploads need a slot too");
    // The title's own occlusion queries. One of the title's brackets takes as
    // many of these as it covers render passes, because a Vulkan query has to
    // begin and end inside one of those, and their counts are summed. The pool
    // is a ring, so brackets whose counts are not in yet keep theirs.
    //
    // Long enough for several frames' brackets: a bracket whose count is not
    // in when the ring comes back round to it has to be waited for. Advanced
    // Warfare's levels bracket ~150 a second, so 256 would do; the room is
    // cheap and keeps any burst from waiting. MW2_QUERY_RING shortens it.
    constexpr uint32_t kMaxGuestQueries = 64;
    constexpr uint32_t kGuestQueryRing = 64 * kMaxGuestQueries;

    // A tile of EDRAM is one surface however the title declares it, so the key
    // holds the host format: 8_8_8_8 and its gamma twin are one image, which is
    // what a title relies on when it resolves a pass it drew under the other name.
    //
    // And the scale the image is drawn at (PassScale): a shadow map's pass
    // draws its colour surface at the shadow maps' scale, and another pass
    // with a colour surface at the same tile and pitch -- the half-size
    // particles share the spots' -- at the frame's, each into its own image.
    // Nothing reads one pass's colour through the other's.
    struct TargetKey
    {
        uint32_t baseTile = 0, pitch = 0, format = 0, samples = 0;
        bool depth = false;
        uint32_t scale = 0;
        auto operator<=>(const TargetKey&) const = default;
    };

    // Everything about a pipeline: the two shaders, the formats of the targets
    // they draw into (dynamic rendering: there is no render pass object), and
    // the fixed-function register bits they are drawn with.
    struct PipelineKey
    {
        uint64_t vertexShader = 0, pixelShader = 0;
        uint32_t colourFormat = 0, depthFormat = 0;
        uint32_t topology = 0;
        uint32_t blendControl = 0;
        uint32_t colourMask = 0;
        uint32_t samples = 1;   // the render pass's, so the rasteriser matches it
        uint32_t depthControl = 0; // for legacy mode where depth/stencil is static
        uint32_t modeCntl = 0;     // for legacy mode where cull/frontface is static
        // 1: the pixel shader with its alpha test specialised away
        // (shader::kAlphaTestSpecId), for a draw with the test off.
        uint32_t noAlphaTest = 0;
        // The forms the two shaders' modules are in (VertexMade, PixelMade
        // below), 0 for the modules that fit everything. Also keeps the key
        // whole words with no padding (WordsHash).
        uint32_t forms = 0;
        auto operator<=>(const PipelineKey&) const = default;
    };

    // PipelineKey::forms: the vertex shader's form (shader::form), and
    // kPlainPixel where the pixel shader is the module made to take no record
    // (a draw that writes no colour's, which reads none).
    constexpr uint32_t kPlainPixel = 1u << 20;
    inline uint32_t VertexMade(uint32_t forms)
    {
        return (forms & shader::form::kFormed) ? forms & ~kPlainPixel : 0;
    }
    inline uint32_t PixelMade(uint32_t forms) { return (forms & kPlainPixel) ? shader::form::kFormed : 0; }
    // Where a shader is among the shaders (State::shaders): by its microcode's
    // hash, and a module in a form by a number made of the two.
    inline uint64_t FormKey(uint64_t hash, uint32_t made)
    {
        return made ? hash ^ ((uint64_t(made) + 1) * 0x9E3779B97F4A7C15ull) : hash;
    }

    // A rendering instance's beginning, as the recorder makes it: the two
    // attachments' views, the area, and where there is no dynamic rendering
    // the render pass and framebuffer. Kept by value, so the instance can be
    // begun again after a segment boundary closed it (ResumeRendering).
    struct PassBegin
    {
        VkImageView colour = VK_NULL_HANDLE, depth = VK_NULL_HANDLE;
        VkExtent2D area{};
        VkRenderPass legacyPass = VK_NULL_HANDLE;
        VkFramebuffer legacyFramebuffer = VK_NULL_HANDLE;
        void operator()(VkCommandBuffer command) const;
    };

    struct Resolved;
    struct Target
    {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        uint32_t guestFormat = 0;   // for the report
        uint32_t width = 0, height = 0;
        bool depth = false;
        uint32_t scale = 1;         // how many times the title's size the image is, each way
        // The console's 2x and 4x surfaces are drawn with that many samples
        // here. A multisampled image can be neither blitted, copied nor
        // sampled, so every read of one is a resolve: straight into the copy
        // the title asked for, or -- for a dump, or a depth copy landing lower
        // in its surface than the rectangle sits -- into a single-sampled twin
        // the same size, made on first use.
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        VkImage singleImage = VK_NULL_HANDLE;
        VkDeviceMemory singleMemory = VK_NULL_HANDLE;
        VkImageView singleView = VK_NULL_HANDLE;
        // A surface nothing presents looks exactly like a surface nothing draws into.
        uint64_t draws = 0, presented = 0;
        // Colour draws this frame; a multisampled target with any is the world pass.
        uint64_t colourDrawsThisFrame = 0;
        // How many presented frames drew colour into this target at all. A
        // surface the title fills every frame and one it fills every third
        // are the same total and a different picture.
        uint64_t framesWithColour = 0;
        // A depth target holding what the EDRAM clear leaves, zero, in every
        // sample: no instance has been opened on it since it was cleared or,
        // with MW2_CHIP_CUTS, none of the draws in those instances could
        // write depth or stencil (`depthOpened`: one has been opened).
        bool depthEmpty = false, depthOpened = false;
        // The lowest row a resolve has asked of it, which may be below what
        // it has: a draw whose scissor names no height grows it that far.
        uint32_t rowsRead = 0;
        // The frame that clear happened in, for the pass trace.
        uint64_t depthClearedIn = UINT64_MAX;
        // A surface of the scene's (renderer_scene.cpp): the part of it, from
        // its first pixel, its contents were last drawn in, which is what a
        // resolve stretches over the title's rectangle. 0 for any other.
        uint32_t drawnWidth = 0, drawnHeight = 0;
        // Whether the device stretches an image of this format into another
        // (a blit, filtered for colour), which a resolve out of a scene's
        // surface drawn smaller is.
        bool stretches = false;
        // MW2_CHIP_CUTS=exchange: the image can take a resolve's place, and
        // which of those images it is (Resolved::number); the sRGB view a
        // copy has; and the copy that holds this surface's contents since the
        // last exchange, until they are written over or asked for.
        bool exchanges = false;
        uint32_t number = 0;
        VkImageView gammaView = VK_NULL_HANDLE;
        Resolved* lent = nullptr;
    };

    struct Shader
    {
        shader::Translation translation;
        // Null where the library stands for it (vk::shaders::Build).
        VkShaderModule module = VK_NULL_HANDLE;
        // The shader compiled on its own, as a pipeline library for its stage
        // (renderer_libraries.cpp); null on a device without them.
        VkPipeline library = VK_NULL_HANDLE;
        // A pixel shader's library with the alpha test specialised away, for
        // draws with the test off (vk::shaders::Built); null where none.
        VkPipeline noAlphaTestLibrary = VK_NULL_HANDLE;
        shader::Type type = shader::Type::Vertex;
        // The microcode, kept so the shader cache can be written; empty for
        // a module in a form (`made`, shader::form), which the cache leaves
        // out: it is made again from the draw's own copy of the microcode.
        std::vector<uint32_t> code;
        uint32_t made = 0;

        // Whether a pipeline can be made with it.
        bool Usable() const { return module != VK_NULL_HANDLE || library != VK_NULL_HANDLE; }
    };

    // What a pipeline's output stage is built from: the blend, the write mask,
    // and the targets' formats and sample count.
    struct OutputKey
    {
        uint32_t blendControl = 0, colourMask = 0;
        uint32_t colourFormat = 0, depthFormat = 0, samples = 1;
        auto operator<=>(const OutputKey&) const = default;
    };

    struct RenderPassKey
    {
        VkFormat colourFormat = VK_FORMAT_UNDEFINED;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        auto operator<=>(const RenderPassKey&) const = default;
    };

    struct FramebufferKey
    {
        VkRenderPass pass = VK_NULL_HANDLE;
        VkImageView colourView = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        uint32_t width = 0;
        uint32_t height = 0;
        auto operator<=>(const FramebufferKey&) const = default;
    };

    // A pipeline a previous run needed, with the formats its render pass was
    // built from, so it can be rebuilt before the title asks for it.
    struct Recorded
    {
        uint64_t vertexShader = 0, pixelShader = 0;
        uint32_t colourFormat = 0, depthFormat = 0;
        uint32_t topology = 0, depthControl = 0, blendControl = 0;
        uint32_t colourMask = 0, modeCntl = 0;
        uint32_t samples = 1;
    };

    // A resolve that is not the frame is the title handing itself a texture:
    // the pixels never go through guest memory here, the destination address
    // names one of these images and a fetch of that address binds it.
    struct Resolved
    {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        // The same image seen as sRGB, for a fetch constant that asks the
        // sampler to linearise. A title that keeps a surface gamma-encoded
        // -- MW2 draws the world into 8_8_8_8_GAMMA -- reads it back through
        // a fetch whose component signs say `gamma`, and the hardware undoes
        // the encode on the way into the shader. Without this the post chain
        // encodes once per hop and the quarter-resolution buffers come out
        // gamma-encoded twice, which is a white band along the bottom of the
        // screen wherever the near depth of field blends them in.
        VkImageView gammaView = VK_NULL_HANDLE;
        VkFormat format = VK_FORMAT_UNDEFINED;
        uint32_t width = 0, height = 0;
        uint32_t scale = 1;         // the surface's it was copied out of
        // A depth resolve is sampled through a depth-only view; the title reads
        // the scene's depth as an ordinary texture.
        bool depth = false;
        // For a depth copy out of a multisampled surface, which is resolved
        // into it by a rendering instance: the image is an attachment too,
        // through this view of both aspects.
        VkImageView attachmentView = VK_NULL_HANDLE;
        // The surface the last colour resolve copied out of.
        TargetKey from{};
        // The frame the last resolve landed in this image. The first resolve
        // of a frame may discard what was there; a later one -- the second
        // shadow cascade -- must keep it.
        uint64_t writtenFrame = UINT64_MAX;
        // The same texels as a volume, for a title that fetches the copy as
        // one (MakeResolveVolume): made once a fetch has said so.
        VkImage volume = VK_NULL_HANDLE;
        VkDeviceMemory volumeMemory = VK_NULL_HANDLE;
        VkImageView volumeView = VK_NULL_HANDLE;
        uint32_t volumeDepth = 0;
        // The frame of which this image itself was handed to the window
        // (MW2_CHIP_CUTS=straight), which must have taken it before the image
        // is written again.
        uint64_t shown = 0;
        // MW2_CHIP_CUTS=exchange: the image can take a surface's place. The
        // number goes with the image, for the texture cache: an entry there
        // keeps one view. `lentBy`: the surface whose contents are here alone.
        bool exchanges = false;
        uint32_t number = 0;
        Target* lentBy = nullptr;
        // MW2_CHIP_CUTS=parts: nothing was stretched into this image; the
        // scene's part, kept at its own size, is what fetches of it read
        // (renderer_postscene.cpp).
        bool hollow = false;
    };

    // The size a fetch gave a resolve's copy it reads as a volume.
    struct VolumeShape
    {
        uint32_t width = 0, height = 0, depth = 0;
        auto operator<=>(const VolumeShape&) const = default;
    };

    // One image per guest address was a race as soon as the frames were let
    // to overlap: the composite of frame N samples the image while frame
    // N+1's resolve is already blitting into it, which showed as blue
    // speckle along every high-contrast edge. A copy per frame slot, chosen
    // once a frame -- not once a resolve, because the title resolves each
    // shadow cascade separately into the same destination and the second
    // must not land in a different image from the first.
    struct ResolveRing
    {
        Resolved copies[kFrameSlots];
        uint32_t newest = 0;        // the copy the last resolve wrote
        uint64_t frame = UINT64_MAX;  // and the frame it wrote it in
    };

    // A depth copy and a colour copy at one address are two images, each with
    // its ring. Black Ops III copies its shadow maps out to the memory it
    // copies its colour table and its bloom to later in the frame; one ring
    // for the address made the image again twice a frame, each time waiting
    // for the GPU to finish everything (RetireBeforeDestroy). An address is
    // of a page, so its lowest bit is free to say which.
    inline uint32_t ResolveKey(uint32_t address, bool depth) { return address | (depth ? 1u : 0u); }

    // The surface each resolve destination is the start of, as
    // RB_COPY_DEST_PITCH describes it. A resolve whose address falls inside
    // one of these is writing part of that surface, not a surface of its own.
    struct ResolveSurface { uint32_t bytes = 0, rowBytes = 0; uint64_t frame = 0; };

    struct State
    {
        bool ready = false;
        VkDevice device = VK_NULL_HANDLE;
        VkPhysicalDevice physical = VK_NULL_HANDLE;
        VkQueue queue = VK_NULL_HANDLE;
        VkPhysicalDeviceMemoryProperties memory{};
        uint32_t uniformAlignment = 256;
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        // Whether the console's multisampled surfaces are drawn multisampled
        // (MW2_NO_MSAA=1 turns it off), and the counts the device offers for
        // colour, depth and stencil alike.
        bool msaa = false;
        VkSampleCountFlags sampleCounts = VK_SAMPLE_COUNT_1_BIT;
        // Whether a depth resolve may leave the stencil beside it unresolved
        // (independentResolveNone): it stays attached, kept, and costs nothing.
        bool stencilUnresolved = false;
        // MW2_SCALE: how many times wider and taller than the title's every
        // EDRAM surface and resolve copy is. The title is not told: a Target's
        // and a Resolved's sizes, and every rectangle worked out from the
        // registers, stay the title's, and are multiplied where they are
        // handed to Vulkan (Scaled).
        uint32_t scale = 1;
        // MW2_SHADOW_SCALE: the same for the surfaces the title draws its
        // shadow maps in and their copies, at least `scale` (PassScale).
        uint32_t shadowScale = 1;

        // The console's command processor runs while the title builds the next
        // frame. A slot owns the command buffer it records into, the fence that
        // says when the GPU has finished with it, and its own window of the
        // arena -- so nothing a submitted slot is still reading gets
        // overwritten underneath it.
        struct Slot
        {
            VkCommandPool commands = VK_NULL_HANDLE;
            // One a segment of the submission (vk::textures::EndSegment),
            // made as submissions need more; the first is the frame's start.
            std::vector<VkCommandBuffer> buffers;
            VkFence fence = VK_NULL_HANDLE;
            uint32_t arenaBase = 0;
            // Set 2 for this slot: the arena from arenaBase on, so a draw's
            // arena offsets are relative to its slot and each slot alone has to
            // be within one storage buffer's reach, not all of them together.
            VkDescriptorSet memorySet = VK_NULL_HANDLE;
            // The slot's share as texels of four floats and of four dwords,
            // for the vertex shaders (bindings::kArenaTexels,
            // kArenaTexelWords); null where they read the storage buffer alone.
            VkBufferView arenaTexels = VK_NULL_HANDLE, arenaTexelWords = VK_NULL_HANDLE;
            bool inFlight = false;
            uint64_t serial = 0;   // which submission it holds
            // The recorder's queue just past that submission: until the
            // recorder gets there the fence has not been handed to the queue,
            // and still says what it said about the one before.
            uint64_t queuedAt = 0;
            // Vertex data kept in this slot's share from one of its frames
            // to the next, where there is no shadow of guest memory
            // (renderer_arena.cpp, KeptWindow): ranges of guest physical
            // memory by where they start, each with where it ends, where
            // its copy is, the watch's stamp for its pages, the last frame
            // to draw from it, and the endianness its bytes were exchanged
            // for as they were copied (CopyVertices). `met`: the ranges met
            // once and not copied yet, with the stamp and frame of the
            // meeting. The copies are handed out from the share's end
            // downwards, `keptBytes` of it, the frame's own from its start
            // up. A range another took the place of leaves its own, with
            // its size, in `keptFreed` until the frame is done, and then in
            // `keptSpare`, by place, for the ranges that come. `keptLet`:
            // what the slot lets go of when it next begins a frame.
            //
            // Every vertex fetch of every draw looks its window up here, so
            // the ranges are two rows in the order of their starts, the
            // starts by themselves: a few kilobytes that stay in the
            // processor's nearest cache and are searched there. As trees
            // (std::map) each look-up walked a dozen nodes scattered over
            // the heap, and a window that is not kept walked three of them:
            // 6% of the ring consumer in Team Player on the AYN Thor. `met`
            // is a table with one range in a place: a range another pushes
            // out is met again, a frame later than it would have been.
            struct Kept { uint32_t end, at; uint64_t stamp, frame; uint32_t endian; };
            struct Met { uint32_t from, end; uint64_t stamp, frame; };
            enum class Let : uint8_t { None, Stale, All };
            static constexpr uint32_t kMetRanges = 4096;
            std::vector<uint32_t> keptStarts;
            std::vector<Kept> kept;
            Met met[kMetRanges]{};
            std::map<uint32_t, uint32_t> keptSpare;
            std::vector<std::pair<uint32_t, uint32_t>> keptFreed;
            uint32_t keptBytes = 0;
            Let keptLet = Let::None;
        };
        Slot slots[kFrameSlots];
        uint32_t slot = kFrameSlots - 1;   // BeginFrame moves on before it records
        // The current segment's command buffer. Commands go into it through
        // Record, never directly: the recorder thread owns it (recorder.h).
        VkCommandBuffer command = VK_NULL_HANDLE;
        // The submission so far, in the order the queue runs it: each ended
        // segment's uploads (when it had any) and then its draws.
        std::vector<VkCommandBuffer> ended;
        uint32_t segment = 0;          // the current one's index into its slot's buffers
        bool segmentDraws = false;     // a draw has been recorded into it
        uint64_t segments = 0, completions = 0;
        // A segment boundary whose settling is left to the segment's end
        // (CloseSegment): the decision the recorder waits for there, null
        // when none is pending; the buffer the segment's draws go into if it
        // is a split; how many of the slot's decisions the frame has used,
        // and how many boundaries were settled as joins.
        SegmentGate* gate = nullptr;
        VkCommandBuffer gateNext = VK_NULL_HANDLE;
        uint32_t gatesUsed = 0;
        uint64_t segmentsJoined = 0;
        // Separate from the frame's, for work that cannot go inside one: the first
        // transition of a render target out of UNDEFINED, and the dumps.
        VkCommandPool setupCommands = VK_NULL_HANDLE;
        VkCommandBuffer setup = VK_NULL_HANDLE;
        VkFence setupFence = VK_NULL_HANDLE;

        // One host-visible buffer holding everything a draw reads that is not
        // a texture: constant snapshots, vertex data, index buffers.
        VkBuffer arena = VK_NULL_HANDLE;
        VkDeviceMemory arenaMemory = VK_NULL_HANDLE;
        uint8_t* arenaMapped = nullptr;
        uint32_t arenaBytes = 0;       // what the device actually gave us
        // Where the shadow of guest physical memory starts in the same buffer,
        // just past the arena; 0 when there is none.
        uint32_t shadowBase = 0;
        uint64_t completedSerial = 0;   // see NoteCompleted
        uint64_t streamWriteSegments = 0;   // see BeforeStreamWrite
        struct DrawRecord* drawRecord = nullptr;   // the draw being recorded, in a flash hunt
        // The frame rate in play: world frames from the start of play to the
        // last, which leaves the loading screen and the menus out of it. Play
        // starts with the first run of kPlayStreak world frames in a row: a
        // lone world frame on the loading screen started it four seconds of
        // team menu early, and read 54 a second for a game drawing 59.
        static constexpr uint64_t kPlayStreak = 30;
        uint64_t worldFrames = 0, worldStreak = 0;
        std::chrono::steady_clock::time_point firstWorldAt, lastWorldAt, streakFrom;
        uint32_t arenaSlotBytes = 0;   // one slot's share of it
        uint32_t arenaBase = 0;        // where the current slot's share starts
        uint32_t arenaUsed = 0;        // and how much of that share is spent

        // The two streams a merged draw reads (bindings.h): encoded indices,
        // and draw table entries. Each is handed out in order from a chunk
        // of the slot's share, so what consecutive draws put in one lies in
        // a row -- which the arena's own allocations, with every draw's
        // constants and vertex data between them, do not. Bytes, relative to
        // the slot; dropped at the reset.
        struct Stream { uint32_t at = 0, end = 0; };
        Stream indexStream, tableStream;
        // The draw table being filled: where it starts, in dwords, and how
        // many entries draws have taken. Draws go on taking entries of one
        // table whatever state changes between them, until it is full or
        // its chunk is (PlaceInTable).
        uint32_t drawTable = 0, drawTableEntries = 0;
        bool drawTableOpen = false;
        // kMostTableEntries, or fewer where the device's largest index value
        // (maxDrawIndexedIndexValue) is smaller than 2^31.
        uint32_t mostTableEntries = kMostTableEntries;

        // What is already in the arena this frame, so a draw that reads the same
        // thing as the last one does not copy it again. Dropped at the reset.
        struct Cached
        {
            uint64_t stamp = 0, base = 0; uint32_t at = 0; bool valid = false;
            // For a constant window: how many of the 256 the copy actually
            // holds, so a draw needing more than the cached copy covers is not
            // handed it.
            uint32_t count = 0;
        };
        Cached pixelWindow;               // the pixel program's constants
        // The vertex program's constants (bindings.h): where in this slot's
        // arena each block of 16 was copied, at which register stamp, and the
        // table that points at them.
        struct ConstantBlock { uint64_t stamp = 0; uint32_t at = 0; bool valid = false; };
        ConstantBlock constantBlocks[bindings::kConstantFileBlocks];
        Cached constantTable;
        // The table as the next copy of it would be, kept up as blocks are
        // copied: the vec4 index of each of the window's blocks, 0 for none
        // yet.
        uint32_t constantTableWords[bindings::kConstantTableWords]{};
        // Where the vertex constants' uniform window is (bindings::kVertexConstants):
        // its start in the slot's share, in bytes, UINT32_MAX for none yet this
        // frame, and how many of its bytes the copies of blocks have taken.
        uint32_t vertexWindow = UINT32_MAX, vertexWindowUsed = 0;
        // The vertex windows draws copied this frame, by buffer and byte
        // order (guest physical address << 2 | endian): where the copy is, the
        // dwords of the buffer it holds, and the watch's stamp from just
        // before it was made. A later draw reading inside one draws from it
        // while the watch says no page of its window was written since
        // (gpu::watch::Unwritten). Dropped at the reset.
        struct FrameCopy { uint32_t base = 0, first = 0, dwords = 0; uint64_t stamp = 0; };
        std::unordered_map<uint64_t, FrameCopy> frameCopies;
        Cached fetchBlock, booleans, loops;
        uint32_t fetchSubs[3]{};          // what fetchBlock was assembled for
        uint32_t fetchPairs[3]{};         // and which of its pairs it holds
        uint32_t fetchTexels[3]{};        // and which of those it points at a multiple of four dwords
        // The first dword of each fetch pair as the last block written has
        // it, for a draw table entry to hold (bindings::kHeaderWords): the
        // arena is not memory to read it back from.
        uint32_t fetchFirst[bindings::kFetchSlots]{};

        // The title's own occlusion queries. A bracket can outlive a command
        // buffer, so its queries are reset when the title opens it.
        VkQueryPool guestQueries = VK_NULL_HANDLE;
        uint32_t guestQueryFirst = 0;   // the bracket in progress's first query
        uint32_t guestQueryCount = 0;   // and how many of them it has used
        uint32_t guestQueryNext = 0;    // where the next bracket starts in the ring
        uint32_t guestQueryRing = kGuestQueryRing;  // how much of the pool the ring uses
        // Queries a finished submission left without a count (Read).
        uint64_t guestQueriesUnanswered = 0;
        // The scale of the pass each query in the ring counted in.
        uint8_t guestQueryScale[kGuestQueryRing]{};
        // And the share of the title's pixels that pass drew (the scene drawn
        // smaller): a count is of that many of the title's.
        float guestQueryShare[kGuestQueryRing]{};
        // Brackets submitted whose counts the GPU has not produced yet.
        struct PendingQuery
        {
            uint32_t first = 0, count = 0, tag = 0;
            uint32_t slot = 0;
            uint64_t serial = 0;
            bool read = false;          // counted already, waiting to be handed over
            uint64_t samples = 0;
        };
        std::vector<PendingQuery> pendingQueries;
        uint64_t submissionSerial = 0;
        bool guestCounting = false;     // between the title's two events
        bool guestQueryOpen = false;    // one is open in the current render pass

        VkDescriptorPool descriptors = VK_NULL_HANDLE;

        std::map<TargetKey, Target> targets;
        // The last target EnsureTarget answered for colour and for depth: a
        // draw asks for both, and the same two as the draw before it, nearly
        // always. Forgotten whenever the map loses an entry.
        struct LastTarget { TargetKey key; Target* target = nullptr; };
        LastTarget lastTargets[2];
        std::unordered_map<PipelineKey, VkPipeline, WordsHash> pipelines;
        // The last pipeline EnsurePipeline answered, while no optimised one
        // has replaced an entry since (pipelinesOptimised): draws come in runs
        // with one pipeline, and the key's hash was a few percent of a draw.
        PipelineKey lastPipelineKey{};
        VkPipeline lastPipeline = VK_NULL_HANDLE;
        uint64_t lastPipelineSwaps = 0;
        // The pipelines found lately, by their key, for the draw whose key
        // is not the last one's: good while no pipeline has been replaced
        // by its optimised form since (pipelinesOptimised).
        struct RecentPipeline { PipelineKey key{}; VkPipeline pipeline = VK_NULL_HANDLE; uint64_t swaps = 0; };
        static constexpr uint32_t kRecentPipelines = 256;
        RecentPipeline recentPipelines[kRecentPipelines];
        // MW2_ASYNC_PIPELINES: the pipelines draws are being skipped for
        // while the workers build them (PipelineWhenReady). The consumer's
        // alone.
        struct Awaited
        {
            // Each one, and the frame its first draw was skipped in.
            std::unordered_map<PipelineKey, uint64_t, WordsHash> since;
            // How many pipelines had been published when `since` was last
            // checked against them.
            uint64_t settledAt = 0;
            // The last key answered "not yet" and how many pipelines had
            // been published then: the draws after it with the same key ask
            // nothing more until that number moves.
            PipelineKey lastKey{};
            uint64_t lastPublished = 0;
            bool lastValid = false;
            // The keys of `recorded` below, so that one waited for is not
            // put there twice.
            std::unordered_set<PipelineKey, WordsHash> recorded;
            bool recordedSeeded = false;
        };
        Awaited awaited;
        // What is left of the time the consumer may stand still for those
        // pipelines (WaitForPipeline), in microseconds, and the frame it
        // was last added to in; full at the first wait.
        struct PipelineWait { uint64_t left = 0, frame = 0; bool begun = false; };
        PipelineWait pipelineWait;
        std::unordered_map<uint64_t, Shader> shaders;
        // The usable shaders of each type ShaderFor answered with lately, by
        // their hash: draws come in runs with the same pair, a pass goes
        // round a few dozen pairs, and an entry stays where it is until the
        // map is cleared. With the last one alone remembered, every change
        // of shader took the lock and walked the map; and so did one draw in
        // four with 64 places, a scene's vertex shaders being there in their
        // forms too (MW2_LEAN_VS).
        static constexpr uint32_t kRecentShaders = 1024;
        struct { uint64_t hash; const Shader* shader; } lastShader[2][kRecentShaders]{};
        // The state-only libraries: the input assembly for each topology, and
        // the output stage for each OutputKey.
        std::map<uint32_t, VkPipeline> inputLibraries;
        std::map<OutputKey, VkPipeline> outputLibraries;
        // Fast-linked pipelines an optimised one has replaced; the GPU may
        // still be drawing with them, so they go at shutdown.
        std::vector<VkPipeline> replacedPipelines;
        uint64_t shadersBuiltAtDraw = 0, pipelinesLinked = 0, pipelinesOptimised = 0;
        // MW2_LEAN_VS: the pipelines of modules in a form that draws have asked
        // for (FormPipeline), and how many of those are there. The consumer's
        // alone.
        struct FormAsked
        {
            VkPipeline libraries[4] = {};
            uint64_t indices = 0;       // drawn without it so far
            bool handed = false;        // to the optimiser, or not to be had
        };
        std::unordered_map<PipelineKey, FormAsked, WordsHash> formsAsked;
        uint64_t formPipelines = 0;
        std::vector<Recorded> recorded;   // for the shader cache

        // What the command buffer was last told, so a draw that asks for the same
        // thing does not say it again. All of this survives a render pass boundary -- only
        // an incompatible pipeline layout would invalidate the sets, and there
        // is one layout -- so it is reset per command buffer, in BeginFrame.
        struct Bound
        {
            VkPipeline pipeline = VK_NULL_HANDLE;
            // The last draw's record, and where it is: the next draw names the
            // same one when nothing in it differs.
            uint32_t record[bindings::kRecordMostWords]{};
            uint32_t recordWords = 0, recordAt = 0;
            bool recordValid = false;
            VkViewport viewport{};
            VkRect2D scissor{};
            bool viewportValid = false, scissorValid = false;
            float depthBias[2]{};   // constant, slope
            bool depthBiasValid = false;
            uint32_t stencil[2]{};  // RB_STENCILREFMASK for front and back faces
            bool stencilValid = false;
            uint32_t modeCntl = 0;       // PA_SU_SC_MODE_CNTL: culling and winding
            bool facesValid = false;
            uint32_t depthControl = 0;   // RB_DEPTHCONTROL: the depth and stencil tests
            bool depthTestsValid = false;
            VkBuffer indexBuffer = VK_NULL_HANDLE;
            VkIndexType indexType = VK_INDEX_TYPE_UINT32;
            // Where the last draw's indices end in the index buffer, and the
            // draw table they are for: the next draw joins it in one
            // hardware draw when its own start there, for the same table,
            // and it changes no state. UINT32_MAX after a draw nothing may
            // join: one without indices, or whose primitives run on into
            // the next draw's indices (a strip, a fan, a list cut short).
            uint32_t runEnd = UINT32_MAX, runTable = 0;
            // Where the pixel constants set 2 is bound at are in the slot's
            // share, on a device that takes them as a uniform block
            // (bindings::kPixelConstants); UINT32_MAX before a draw has said.
            uint32_t pixelConstants = UINT32_MAX;
            // And the vertex constants' window (bindings::kVertexConstants).
            uint32_t vertexWindow = UINT32_MAX;
        };
        Bound bound;

        bool recording = false;
        // The rendering instance open in the command buffer, by its two
        // attachments; null when none is.
        VkImageView currentColour = VK_NULL_HANDLE, currentDepth = VK_NULL_HANDLE;
        // How that instance was begun, and that the recorder may have closed
        // it at a segment boundary since (CloseSegment): the next draw into
        // it asks for it again (ResumeRendering).
        PassBegin pass;
        bool passUnsure = false;
        // The open pass's size and sample count. Values, not the target: a
        // target that grows is replaced, and a pointer to it would dangle.
        uint32_t currentWidth = 0, currentHeight = 0, currentSamples = 1;
        uint32_t currentScale = 1;
        float currentShare = 1.0f;
        // MW2_SCENE_TEXTURE_LOD (renderer_draw.cpp): what the open pass's
        // pixel shaders add to each texture's LOD bias, in 32nds of a level;
        // 0 but in a scene surface drawn smaller. The key's share of the way
        // from the drawn part's own mip to the whole scene's, 0 to 1.
        int32_t sceneLodBias = 0;
        float sceneLodShare = 0.0f;

        // MW2_SCENE_DYNAMIC (renderer_scene.cpp): the scene drawn in a part
        // of its surfaces while the graphics chip is late with a frame.
        struct Scene
        {
            // The shares of the scene's width and height it is drawn at.
            // The last two are for a chip nobody here has measured, which
            // starts at the console's scene whatever it is: at 58% that
            // scene is the 582x336 an Adreno 650's own smaller one comes
            // down to.
            static constexpr float kShares[] = { 1.0f, 0.92f, 0.84f, 0.76f, 0.70f, 0.64f, 0.58f };
            static constexpr uint32_t kLevels = uint32_t(std::size(kShares));
            bool on = false;
            // MW2_SCENE_SHARE: no stepping, one step, or it and the whole
            // scene in turn every so many frames.
            bool stepping = true;
            uint32_t fixed = 0, turn = 0;
            uint32_t pitch = 0;             // of the scene's surfaces in EDRAM
            uint32_t width = 0, height = 0; // the title's scene
            // What this frame's scene is drawn as, and the step it is of.
            uint32_t drawnWidth = 0, drawnHeight = 0, level = 0;
            // The window being measured: the chip's busy time, the renderer's
            // own time (renderer_scene.cpp's OwnSoFar), its waits for the chip
            // and the wall's clock at its start, its frames so far, the frames
            // still to pass before one starts, and how many windows in a row
            // had room for the step above; the renderer's own time a frame
            // over the last windows.
            uint64_t busyAt = 0, ownAt = 0, waitAt = 0;
            std::chrono::steady_clock::time_point windowAt{};
            uint32_t frames = 0, settle = 0, calm = 0;
            double ownNs = 0;
            // The frames' pace over the last windows of play (scene_pace.h);
            // the windows measured so far, the one the last step up came at
            // (0: none waiting to be seen to hold), and how many step ups in
            // a row did not hold.
            scene_pace::Pace pace;
            uint32_t windows = 0, upAt = 0, upFails = 0;
            // The share of the chip's time taken to grow with the pixels when
            // the step above is judged, and the share of what a frame is given
            // the step above has to fit in (StartScene; diagnostics builds
            // take MW2_SCENE_PIXELS and MW2_SCENE_ROOM, in percent).
            double pixels = 0.5, room = 0.82;
            // The chip has room for the part's sharpening (MW2_SCENE_SHARPEN,
            // renderer_postscene.cpp): on from a window whose frames it took
            // under nine tenths of their period and held none of up, off from
            // one it held up (scene_pace::ChipHeld).
            bool sharpenRoom = false;
            uint64_t framesAt[kLevels]{};
            // The sharper cutscene (loadboost::SharpScene): on now; the step
            // the scene had when it began, which it goes back to at its end;
            // whether a step up had to come down again in it; and its frames
            // at each step.
            bool sharp = false, backedOff = false;
            uint32_t before = 0;
            uint64_t sharpAt[kLevels]{};
        } scene;

        // So a frame is not overwritten while it is on screen.
        VkImage present[kPresentImages]{};
        // The finished frame copied out for the dumps and the flash recorder.
        VkBuffer readBack = VK_NULL_HANDLE;
        VkDeviceMemory readBackMemory = VK_NULL_HANDLE;
        const uint8_t* readBackMapped = nullptr;
        // The scene's luminance copied out for the title to read (Advanced
        // Warfare, renderer_resolve.cpp); how many reached guest memory and
        // how many frames after their resolves, in all.
        VkBuffer luminanceBack = VK_NULL_HANDLE;
        VkDeviceMemory luminanceBackMemory = VK_NULL_HANDLE;
        const uint8_t* luminanceBackMapped = nullptr;
        uint64_t luminanceWrites = 0, luminanceFramesLate = 0;
        VkDeviceMemory presentMemory[kPresentImages]{};
        uint32_t presentIndex = 0;
        // The frame each image last held, which the window must have taken
        // before the image is drawn over.
        uint64_t presentSerial[kPresentImages]{};
        // The display's colour table as each frame handed straight to the
        // window goes through it, kept under the same rule.
        uint32_t presentTable[kPresentImages][256]{};
        // The present images' size: the title's frame times the scale (Initialise).
        uint32_t presentWidth = 0, presentHeight = 0;

        std::unordered_map<uint32_t, ResolveRing> resolvedTo;
        // The width a fetch gives the texture at a resolve destination, where
        // it is narrower than the surface's pitch: the pitch is the width
        // rounded up to 32 texels, and a fetch normalises its coordinates
        // over its own width. A copy made as wide as the pitch stretches what
        // it holds -- a 960-wide scene's quarter-size buffers are 240 wide in
        // 256-wide surfaces. A copy is made this wide from the resolve after
        // the first fetch.
        std::unordered_map<uint32_t, uint32_t> fetchedWidth;
        // The resolve destinations a draw has fetched as a tiled volume, with
        // the volume's size: the next resolve there fills one as well.
        std::unordered_map<uint32_t, VolumeShape> fetchedVolume;
        uint64_t resolveEpoch = 0;     // moves on at every resolve: resolvedTo may have changed

        // The binding each texture slot got from the last draw that bound it,
        // kept while neither epoch has moved, and across a segment's end as
        // texture_answer.h says (TexturesFor).
        using TextureSlot = vk::textures::answer::Answer;
        TextureSlot textureSlots[vk::textures::kSlots]{};
        // The last answers for any slot, by a hash of the fetch: 64 entries.
        TextureSlot recentTextures[64]{};
        uint64_t textureSlotsKept = 0, textureSlotsLookedUp = 0;
        // Of those kept, the ones answered from an earlier segment's.
        uint64_t textureSlotsAcrossSegments = 0;
        // The title's clears of a depth target (ClearAliasedDepth): made, with
        // their bytes; not needed because no pass had been opened on the
        // target since its last clear; and not needed, with their bytes,
        // because the passes opened on it drew nothing that could write depth
        // or stencil (MW2_CHIP_CUTS).
        uint64_t depthClears = 0, depthClearBytes = 0, depthClearsUnopened = 0;
        uint64_t depthClearsUnwritten = 0, depthClearBytesUnwritten = 0;
        std::map<uint32_t, ResolveSurface> resolveSurfaces;
        std::map<RenderPassKey, VkRenderPass> legacyRenderPasses;
        std::map<FramebufferKey, VkFramebuffer> legacyFramebuffers;

        uint64_t frames = 0, draws = 0, drawsRecorded = 0;

        // ---- counted for the report only; kept through Shutdown ----
        uint64_t resolves = 0, submits = 0;
        // What a first run pays that a later one does not.
        // The pipelines' share is added to by the threads that build them.
        uint64_t translateMicroseconds = 0;
        std::atomic<uint64_t> compileMicroseconds{ 0 };
        uint64_t prewarmMicroseconds = 0;
        uint32_t prewarmed = 0, prewarmWanted = 0;
        // MW2_ASYNC_PIPELINES: draws skipped for a pipeline still compiling,
        // how many of them wrote no colour (a shadow caster, the depth
        // prepass: what a frame checker sees go missing), and the longest
        // any pipeline was waited for, in frames.
        uint64_t drawsAwaitingPipelines = 0, depthDrawsAwaitingPipelines = 0, longestPipelineWait = 0;
        // MW2_ASYNC_SHADERS: draws skipped for a shader still compiling.
        uint64_t drawsAwaitingShaders = 0;
        // The pipelines the consumer built itself, and how long it stood
        // still for them.
        uint64_t pipelinesAtDraw = 0, pipelineAtDrawMicroseconds = 0;
        // How often it stood still for one a worker was building, how
        // often the pipeline came in that time, and the time.
        uint64_t pipelineWaits = 0, pipelineWaitsMet = 0, pipelineWaitMicroseconds = 0;
        // Draws that found their slot's share of the arena full and were
        // made in the next slot's instead (vk::renderer::Draw).
        uint64_t arenaSpills = 0;
        uint64_t arenaWritten[kArenaKinds]{}, arenaReused[kArenaKinds]{};
        // The most of a share its kept vertex data took, and how often a
        // slot let the ranges it had not drawn from lately go, or all of
        // them (Slot::kept).
        uint32_t keptPeak = 0;
        uint64_t keptStale = 0, keptEmptied = 0;
        uint32_t arenaPeak = 0;
        uint64_t vertsTraced = 0, vertsMatched = 0;
        uint64_t passFrames = 0;
        std::vector<std::string> targetSummary;   // the report outlives the images
        uint64_t depthResolves = 0, resolveImagesMade = 0;
        // MW2_CHIP_CUTS=exchange: numbers given to images, resolves that
        // handed the image over, and surfaces copied back into afterwards.
        uint32_t imagesNumbered = 0;
        uint64_t imagesExchanged = 0, imagesCopiedBack = 0;
        // Where a frame's wall clock goes, in nanoseconds. MW2_TIME_RENDER=1.
        uint64_t drawNanoseconds = 0, submitNanoseconds = 0, fenceNanoseconds = 0,
                 resolveNanoseconds = 0, textureNanoseconds = 0;
        // Draw broken down, because "in Draw" does not say which part of it.
        uint64_t constantsNanoseconds = 0, pipelineNanoseconds = 0,
                 recordNanoseconds = 0, setupNanoseconds = 0, indexNanoseconds = 0,
                 stateNanoseconds = 0;
        // Parts of those: finding the two shaders (in the set-up), a draw's
        // vertex windows and fetch block (in the constants); and ending a
        // segment, which is outside Draw.
        uint64_t shaderNanoseconds = 0, vertexNanoseconds = 0, segmentNanoseconds = 0;
        size_t pipelineCount = 0, shaderCount = 0;
        // By reason. Every reason is a string literal, so its address is its key.
        std::unordered_map<const char*, uint64_t> skipped;
    };
    extern State g;

    // ---- the flash hunt's draw list (renderer_diagnostics.cpp) ----
    // Every draw of the last frames a flash hunt keeps, so a mark says which
    // draw differed in the frame that flashed: missing, another texture or
    // another version of one, other constants, other vertex data.
    struct DrawRecord
    {
        uint64_t vertexShader = 0, pixelShader = 0;
        uint32_t colourTile = 0, depthTile = 0, pitch = 0, samples = 0;
        uint32_t primitive = 0, count = 0;
        // Which mesh: its first vertex buffer and its index buffer, physical.
        uint32_t vertexAddress = 0, indexAddress = 0;
        uint32_t depthControl = 0, blend = 0, colourMask = 0, modeCntl = 0, colourControl = 0;
        // Fingerprints: the float windows and fetch constants as the register
        // file holds them, a sample of the vertex windows and indices read.
        uint64_t vertexConstants = 0, pixelConstants = 0, fetchConstants = 0;
        uint64_t vertexData = 0, indices = 0;
        uint32_t textureFirst = 0, textureCount = 0;   // into the frame's textures
        const char* skipped = nullptr;                 // why it was not drawn
    };
    struct DrawTexture
    {
        uint32_t slot = 0, address = 0, format = 0, width = 0, height = 0;
        uint64_t id = 0;
        uint32_t version = 0;      // times its image was staged; 0 for a resolve's
        bool resolved = false;     // a resolve's copy rather than guest memory
    };
    // Null when no flash hunt is keeping frames.
    DrawRecord* BeginDrawRecord(const gpu::RegisterFile& r, uint64_t vertexShader,
                                uint64_t pixelShader, uint32_t primitive, uint32_t count,
                                uint32_t indexAddress);
    void NoteVertexBuffer(uint32_t physical);
    void NoteDrawTexture(uint32_t slot, const gpu::TextureFetch& fetch, uint64_t id, bool resolved);
    void NoteVertexWindow(const uint8_t* bytes, size_t size);
    void NoteConstantWindows(const gpu::RegisterFile& r, uint32_t vertexNeeded, uint32_t pixelNeeded);
    void NoteIndices(const uint8_t* bytes, size_t size);
    // The frame whose picture carries this renderer frame number is done.
    void EndFrameDraws(uint64_t frame, bool worldDrawn);

    // ---- MW2_VIEW_CULL (renderer_viewcull.cpp) ----
    // Whether every vertex of the draw is beyond one plane of the view, so
    // that it rasterises nothing and is not made.
    bool ViewCulled(const gpu::RegisterFile& r, const DrawCall& call, const VkRect2D& scissor);
    void ViewCullFrame(bool world);
    void ReportViewCull();
    // MW2_PLAY_TURN: the cull on or off, as an arm of a turn has it.
    void ViewCullSet(bool on);
    // MW2_PLAY_TURN's `big`: only draws of MW2_VIEW_CULL_BIG triangles or
    // more (512) are asked, or again the setting's least.
    void ViewCullBig(bool big);

    // ---- MW2_INDEX_CACHE (renderer_indexcache.cpp) ----
    // Where a draw's kept indices are: 16-bit ones in host byte order, with
    // no entry of the draw table in them.
    struct CachedIndices
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        uint32_t first = 0;               // in indices, from the buffer's start
        uint16_t lowest = 0, highest = 0; // the vertices they name
    };
    // Whether the draw's 16-bit indices at `address` (guest virtual) are
    // kept, now or from an earlier frame of the slot; `out` says where.
    bool IndicesKept(uint32_t address, uint32_t count, CachedIndices& out);
    void StartIndexCache();
    void StopIndexCache();
    // The slot beginning a frame: its region emptied when it had filled.
    void BeginIndexCache();
    void ReportIndexCache();
    // MW2_PLAY_TURN: on or off, as an arm of a turn has it.
    void IndexCacheSet(bool on);

    // ---- MW2_BALANCE (renderer_balance.cpp) ----
    // Whether the windows of play are measured: MW2_BALANCE, or an arm of
    // MW2_PLAY_TURN names `balance` (the kept indices' buffer is made then).
    bool BalanceWanted();
    // A `balance` arm's turn begins (its side's levers taken) or ends.
    void BalanceTurn(bool on);
    // A frame finished, on the consumer: a window of play measured, and the
    // side changed when two in a row said the other holds the frames back.
    void BalanceFrame(bool world);
    void ReportBalance();

    // ---- MW2_LEAN_VS (renderer_draw.cpp) ----
    // A draw's vertex shader in the form made for what it is drawn with
    // (shader::form): kLeanOutputs, the outputs its pixel shader reads and
    // no others; kLeanLive, of those the ones it can still see, a register
    // it writes before every read being none; kLeanWindow, without the
    // window-to-clip transform where the viewport transform is on.
    // kLeanNothing is a diagnostic: every draw of the world with a vertex
    // shader that does nothing and puts its vertex outside the view, which
    // leaves what the chip does for a triangle before any program runs.
    enum : uint32_t { kLeanOutputs = 1, kLeanWindow = 2, kLeanNothing = 4, kLeanLive = 8 };
    uint32_t LeanForms();
    // MW2_PLAY_TURN: the forms on, as an arm of a turn has them.
    void LeanFormsSet(uint32_t on);

    // ---- MW2_PLAY_TURN (renderer_playturn.cpp) ----
    // The levers an arm of the turn can name.
    enum : uint32_t { kPlayCull = 1, kPlayTable = 2, kPlayDepth = 4, kPlayPost = 8,
                      kPlayOutputs = 16, kPlayWindow = 32, kPlayNothing = 64, kPlayNoMerge = 128,
                      kPlayDestroy = 256, kPlayIndex = 512, kPlayBig = 1024, kPlayWide = 2048, kPlayTrust = 4096,
                      kPlayBalance = 8192, kPlayLive = 16384, kPlayPrepass = 32768, kPlaySpin = 65536,
                      kPlaySmall = 131072, kPlayGuest = 262144, kPlayStream = 524288,
                      kPlayStraight = 1048576, kPlayExchange = 2097152, kPlayParts = 4194304,
                      kPlayShort = 8388608 };
    // The `nomerge` arm: every draw a hardware draw of its own for as long as
    // its turn lasts (MW2_NO_MERGE, for one comparison on one stretch of
    // play). Set between frames, on the ring consumer.
    inline bool g_playNoMerge = false;
    // Whether an arm of the turn names the lever, so that it is started
    // without its own key.
    bool PlayTurnWants(uint32_t lever);
    // A frame finished: the next arm's levers once the turn is up.
    void PlayTurnFrame(bool world);
    inline void Skip(const char* why)
    {
        g.skipped[why]++;
        if (g.drawRecord && !g.drawRecord->skipped) g.drawRecord->skipped = why;
    }
    // A reason more than one file skips for. A reason's address is its key
    // (State::skipped), and a literal's is its own file's.
    inline constexpr char kArenaFull[] = "frame arena full";

    // Where draws read and write an attachment: colour at the output stage,
    // depth and stencil at both tests -- the late one for a shader that can
    // discard. A barrier into or out of an attachment layout names all of it.
    constexpr VkPipelineStageFlags kColourStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr VkAccessFlags kColourAccess =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    constexpr VkPipelineStageFlags kDepthStages =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkAccessFlags kDepthAccess =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // A depth format here carries stencil too, and the two change layout together.
    constexpr VkImageAspectFlags kDepthAspects = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    // A resolve is sampled by vertex programs as well as pixel ones.
    constexpr VkPipelineStageFlags kShaderStages =
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

    // The title's pixels as an image's drawn at `scale` (State::scale).
    inline VkOffset2D Scaled(VkOffset2D at, uint32_t scale)
    {
        return { at.x * int32_t(scale), at.y * int32_t(scale) };
    }
    inline VkExtent2D Scaled(VkExtent2D size, uint32_t scale)
    {
        return { size.width * scale, size.height * scale };
    }
    inline VkOffset3D Scaled(int32_t x, int32_t y, int32_t z, uint32_t scale)
    {
        return { x * int32_t(scale), y * int32_t(scale), z };
    }

    // The scale a pass is drawn at, and its surfaces and their copies made at:
    // the shadow maps' for a pass whose depth registers name the surface the
    // title made for them (shadow_resolution.h), the frame's for any other.
    // Asked with the depth registers and the sample count the pass's targets
    // are keyed with.
    inline uint32_t PassScale(uint32_t depthInfo, uint32_t samples)
    {
        if (g.shadowScale == g.scale) return g.scale;
        static bool known = false;
        if (!known && !(known = shadows::SurfacesKnown())) return g.scale;
        static uint32_t lastInfo = UINT32_MAX, lastSamples = UINT32_MAX, lastScale = 1;
        if (depthInfo != lastInfo || samples != lastSamples)
        {
            lastInfo = depthInfo;
            lastSamples = samples;
            lastScale = shadows::IsShadowMapDepth(depthInfo, samples) ? g.shadowScale : g.scale;
        }
        return lastScale;
    }

    inline uint32_t FindMemory(uint32_t allowed, VkMemoryPropertyFlags want)
    {
        return vk::util::FindMemory(g.memory, allowed, want);
    }
    using vk::util::Barrier;

    // Device commands that come from extensions, looked up once when the
    // renderer starts and only read after that -- the recorder thread calls them.
    struct Dispatch
    {
        PFN_vkCmdBeginRenderingKHR beginRendering = nullptr;
        PFN_vkCmdEndRenderingKHR endRendering = nullptr;
        PFN_vkCmdSetCullModeEXT setCullMode = nullptr;
        PFN_vkCmdSetFrontFaceEXT setFrontFace = nullptr;
        PFN_vkCmdSetDepthTestEnableEXT setDepthTestEnable = nullptr;
        PFN_vkCmdSetDepthWriteEnableEXT setDepthWriteEnable = nullptr;
        PFN_vkCmdSetDepthCompareOpEXT setDepthCompareOp = nullptr;
        PFN_vkCmdSetStencilTestEnableEXT setStencilTestEnable = nullptr;
        PFN_vkCmdSetStencilOpEXT setStencilOp = nullptr;
        PFN_vkCmdDrawMultiEXT drawMulti = nullptr;   // null without VK_EXT_multi_draw
        uint32_t multiDraw = 0;                      // the most one call may make
    };
    inline Dispatch dispatch;

    // A command for the frame's command buffer, made by the recorder thread
    // after the ones before it (recorder.h). `call` takes the command buffer
    // and copies everything else it uses: no pointer to a local, and no `g.`,
    // which is the consumer's and will have moved on by the time it runs.
    template <class Call> inline void Record(Call&& call)
    {
        vk::record::Command(std::forward<Call>(call));
    }

    inline void RecordBarrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout from,
                              VkImageLayout to, VkAccessFlags sourceAccess,
                              VkAccessFlags destinationAccess, VkPipelineStageFlags sourceStage,
                              VkPipelineStageFlags destinationStage)
    {
        Record([=](VkCommandBuffer command) {
            Barrier(command, image, aspect, from, to, sourceAccess, destinationAccess,
                    sourceStage, destinationStage);
        });
    }

    inline bool Timing()
    {
        if constexpr (!diag::kOn) return false;
        static const bool on = diag::Flag("MW2_TIME_RENDER") || diag::Number("MW2_THREAD_BUDGET") != 0;
        return on;
    }

    // MW2_NO_MERGE=1 makes every draw a hardware draw of its own, with a draw
    // table of its own: what merging saves, measured on the device. Read
    // through env::, because the device it is measured on runs a release build.
    inline bool MergingDraws()
    {
        static const bool on = !env::Flag("MW2_NO_MERGE");
        return on && !g_playNoMerge;
    }

    // MW2_COUNT_PRIMITIVES=1: what the draws of the frames in play are made
    // of -- triangles a frame, by the culling they are drawn with, by pass
    // (depth alone or with colour) and by the size of their draw, and how
    // many draws join a run with other textures or another alpha test than
    // the draw before -- reported at the end of the run. Through env::, as
    // MW2_NO_MERGE is.
    inline bool CountingPrimitives()
    {
        static const bool on = env::Flag("MW2_COUNT_PRIMITIVES");
        return on;
    }

    // MW2_ASYNC_PIPELINES=1: a pipeline never built before is compiled by a
    // worker and its draws are skipped until it is there, instead of the
    // consumer stopping for it. The Android app turns it on by default (its
    // setting); unset, as on the desktop, pipelines are compiled at the draw.
    inline bool AsyncPipelines()
    {
        static const bool on = env::Number("MW2_ASYNC_PIPELINES") != 0;
        return on;
    }

    // MW2_ASYNC_SHADERS: with async pipelines, a shader a draw needs that no
    // worker compiled at its load is compiled by them too, ahead of their
    // other work, and its draws skipped until it is there (ShaderFor). On the
    // Switch by default, where the title hands no shader over at load and the
    // consumer compiled each at its first draw: 119 ms apiece on a cold
    // cache, 516 of them in Seoul's first minutes, frames at 1 to 16 a second
    // whenever the player turned to something new. MW2_ASYNC_SHADERS=0 there
    // compiles them at the draw again.
    inline bool AsyncShaders()
    {
#ifdef MW2_SWITCH
        static const bool on = AsyncPipelines() && env::Text("MW2_ASYNC_SHADERS") == nullptr
                                   ? true
                                   : AsyncPipelines() && env::Number("MW2_ASYNC_SHADERS") != 0;
#else
        static const bool on = AsyncPipelines() && env::Number("MW2_ASYNC_SHADERS") != 0;
#endif
        return on;
    }

    // The name of the pixel shader of a draw that leaves no colour behind
    // (shader_build.h).
    inline uint64_t NoPixelHash()
    {
        static const uint64_t hash = vk::renderer::ShaderHash(vk::shaders::kNoPixelCode,
                                                              std::size(vk::shaders::kNoPixelCode));
        return hash;
    }
    // The blend that is not one (gpu::BlendControl::IsPassThrough), which
    // such a draw's pipeline is made with.
    inline constexpr uint32_t kPassThroughBlend = 0x00010001;

    // MW2_DEPTH_ONLY_PIPELINES=0: a draw that writes no colour is drawn with
    // whatever pixel shader, blend and mask the title left loaded, as it was
    // before November 2026, for telling the two apart on a device.
    inline bool DepthOnlyPipelines()
    {
        static const bool on = env::Number("MW2_DEPTH_ONLY_PIPELINES", 1) != 0;
        return on;
    }

    // Accumulates into one of the counters above for as long as it is alive.
    struct Stopwatch
    {
        uint64_t* into;
        std::chrono::steady_clock::time_point began;
        explicit Stopwatch(uint64_t& target)
            : into(Timing() ? &target : nullptr)
        {
            if (into) began = std::chrono::steady_clock::now();
        }
        ~Stopwatch()
        {
            if (!into) return;
            // Nanoseconds: a phase of one draw is a few hundred of them.
            *into += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now() - began).count());
        }
    };

    // ---- renderer_targets.cpp ----
    bool MakeImage(Target& target, VkImageUsageFlags usage, VkImageAspectFlags aspect);
    VkFormat ColourFormatFor(uint32_t format);
    TargetKey DepthKey(uint32_t baseTile, uint32_t format, uint32_t samples, uint32_t scale);
    VkSampleCountFlagBits HostSamples(uint32_t guestSamples);
    Target* FindTarget(const TargetKey& key);
    Target* EnsureTarget(const TargetKey& key, uint32_t width, uint32_t height,
                         uint32_t guestFormat);
    void DestroyTarget(Target& target);
    // A new target leaves UNDEFINED and is cleared before a pass loads it.
    void ClearNewTarget(Target& target);
    // Opens a rendering instance over the two targets (closing the one open,
    // if it is another), with the barriers a render pass's dependencies were.
    // Where nothing in it writes colour, an image lent to a copy stays lent.
    void BeginRendering(Target& colour, const Target& depth, uint32_t width,
                        uint32_t height, bool writesColour);
    // After a segment boundary left to the recorder: opens the instance the
    // consumer has open again, if the boundary closed it.
    void ResumeRendering();
    // What a copy out of a target reads, in TRANSFER_SRC; a multisampled
    // target is resolved into its single-sampled twin first. Outside any pass.
    VkImage BeginReadingColour(Target& target, VkOffset2D at, uint32_t width, uint32_t height);
    void EndReadingColour(Target& target);
    // ---- MW2_CHIP_CUTS=exchange ----
    // A resolve of the whole of a single-sampled surface is a copy of an image
    // into another of its size and format, and the title nearly always writes
    // all of the surface before it reads it again. The two images change
    // places instead. Until the surface is written over, its contents are the
    // copy's alone (Target::lent): whatever loads or reads them has them
    // copied back first (TakeBack), and what fills all of it lets go of them.
    // Whether images are made fit for it, for this run.
    bool ImagesExchange();
    // Whether it was done: `into` is then ready to be sampled. Outside any pass.
    bool ExchangeImages(Target& source, Resolved& into);
    void TakeBack(Target& target);   // outside any pass
    void LetGoOf(Target& target);
    VkImage BeginReadingDepth(Target& target, VkOffset2D at, uint32_t width, uint32_t height);
    void EndReadingDepth(Target& target);
    // A multisampled target's rectangle resolved straight into a destination
    // at the same place (renderer_targets.cpp).
    void ResolveColourInto(Target& target, VkOffset2D at, uint32_t width, uint32_t height, VkImage into);
    void ResolveDepthInto(Target& target, VkOffset2D at, uint32_t width, uint32_t height,
                          VkImage into, VkImageView intoView, VkImageLayout before, VkPipelineStageFlags usedBy,
                          VkImageLayout after, VkAccessFlags readAs, VkPipelineStageFlags readBy);
    void ClearAliasedDepth(uint32_t fromTile);
    void ClearAliasedColour(uint32_t baseTile, uint32_t tilesPerRow, uint32_t across, uint32_t down,
                            uint32_t packed);
    void ClearAfterResolve(const gpu::RegisterFile& r, const gpu::CopyControl& control);
    // Depth targets cleared by rendering instances of their own, so that NVK
    // keeps ZCULL for them (MW2_ZCULL); and a frame finished, which takes
    // MW2_ZCULL_TURN's comparison a step (renderer_targets.cpp).
    bool DepthClearsInPass();
    void ZcullFrame(bool world);
    // A world frame finished, which takes MW2_EARLY_Z_TURN's comparison a
    // step (renderer_draw.cpp).
    void EarlyZFrame(bool world);

    // The scene drawn smaller (renderer_scene.cpp). Whether the device and
    // the switches have it, decided once at start-up; a frame finished, which
    // steps the share; a viewport and scissor of the title's taken to the
    // part drawn; whether a target's contents are in a part of it; and the
    // blit that stretches the title's rectangle out of that part.
    bool StartScene();
    bool Stretches(VkFormat format, bool depth);
    void SceneFrame(bool world);
    // The share the scene is drawn at this frame, for what follows the
    // device's frames beside it (adaptive.h).
    adaptive::Scene SceneNow();
    void SceneReport();
    void ToDrawnScene(VkViewport& viewport, VkRect2D& scissor);
    inline bool DrawnSmaller(const Target& target)
    {
        return target.drawnWidth && (target.drawnWidth != g.scene.width || target.drawnHeight != g.scene.height);
    }
    VkImageBlit SceneBlit(const Target& from, VkImageAspectFlags aspect, VkOffset2D at, VkOffset2D into,
                          uint32_t width, uint32_t height);

    // The title's scene draws into its frame, at the scene's size
    // (renderer_postscene.cpp, MW2_POST_SCENE; the rule is post_scene.h's).
    // With the key unset each returns at its first line. At start-up, at
    // shutdown with the device idle, and for the report; then:
    void StartPostScene();
    void StopPostScene();
    void PostSceneReport();
    // At a resolve, before any of its commands: the image the part
    // of a scene surface drawn smaller is kept in, beside the copy it is
    // stretched into, or null. And the copy into it, the surface readable.
    Resolved* PostScenePartFor(uint32_t destination, const Target& source, uint32_t x, uint32_t y, uint32_t width,
                               uint32_t height);
    void PostSceneKeepPart(Resolved& part, const Target& source, VkImage sourceImage);
    // What a fetch of a hollow copy reads, with its bits for the texture
    // cache's key; and such a copy filled after all, outside any pass.
    const Resolved* PostSceneOnly(uint32_t address, uint32_t ring, const Resolved& copy, uint64_t& key);
    void PostSceneFill(uint32_t address, uint32_t ring, Resolved& copy);
    // Before a colour resolve reads `source`, and at a clear of a target.
    void PostSceneBeforeResolve(const TargetKey& source, bool clearsColour);
    void PostSceneCleared(const Target& target);
    // At a draw, with a command buffer open and the title's scissor: the
    // image it is drawn into in place of its colour target, or null; its
    // viewport and scissor taken there; and the draw recorded.
    Target* PostSceneTarget(const gpu::RegisterFile& r, const TargetKey& colourKey, const Target& colour,
                            gpu::EdramMode mode, const shader::Translation& pixel, const VkRect2D& scissor);
    void PostSceneRewrite(VkViewport& viewport, VkRect2D& scissor);
    void PostSceneDrew(uint64_t pixelShader);
    // What a draw in the part binds where its fetch names `copy`: the kept
    // part, with its bits put into the texture cache's key, or null.
    const Resolved* PostSceneReads(uint32_t address, uint32_t ring, const Resolved& copy, uint64_t& key);
    // The share of the frame's pixels a pass into `colour` draws.
    float PostSceneShare(const Target& colour);
    // At the swap, with the frame's copy; and a frame finished.
    void PostSceneSwap(const Resolved& frame);
    void PostSceneFrame(bool world);
    // MW2_PLAY_TURN: the scene's size or the frame's, as an arm of a turn has it.
    void PostSceneSet(bool on);

    // Traditional render pass and framebuffer fallback for Vulkan 1.1 / Mali
    VkRenderPass GetRenderPass(VkFormat colourFormat, VkFormat depthFormat, VkSampleCountFlagBits samples);
    VkFramebuffer GetFramebuffer(VkRenderPass pass, VkImageView colourView, VkImageView depthView,
                                 uint32_t width, uint32_t height);
    void InvalidateFramebuffers();
    void ClearRenderPassCache();

    // ---- renderer_frame.cpp ----
    bool BeginFrame();
    void OpenGuestQuery();
    void EndPass();
    // See renderer_frame.cpp: the start of each segment's command buffer, and
    // the end of a segment at a point the command processor reports work done.
    void BeginSegmentBuffer();
    void CloseSegment();
    bool Submit(bool wait = false);
    // Whether the recorder has a rendering instance open in its command
    // buffer. The recorder's alone (the consumer's when it records its own
    // commands): a segment boundary settled as a split closes the instance
    // there, and the consumer learns of it only afterwards (CloseSegment).
    bool& RecorderInPass();
    // Before the consumer waits for the recorder: a boundary still unsettled
    // is settled as a split, which the recorder is waiting to hear.
    void ReleaseGate();
    // The last submission the GPU has finished, as of the last time it was
    // asked (NoteCompleted, at the start of every submission's recording).
    uint64_t CompletedSerial();
    void NoteCompleted();
    // Whether the GPU has finished the submission of that serial, which went
    // out in that frame slot: the slot has moved on to a later one (BeginFrame
    // waited for it first), or its fence says so.
    bool SubmissionFinished(uint32_t slot, uint64_t serial);
    // Destroying an image the GPU may still use.
    void RetireBeforeDestroy();
    // Until the GPU has finished the submission a slot holds, if it holds one.
    bool WaitForSlot(State::Slot& slot, const char* what);
    // With `view`, the frame's own image and not a presented one, which goes
    // to the window through `table` (vk::ShowStraight).
    void FinishFrame(VkImage present, VkImageView view = VK_NULL_HANDLE, const uint32_t* table = nullptr);

    // ---- renderer_arena.cpp ----
    // Every one of the five uniform blocks is a straight copy of a window of the
    // register file: the register file *is* the constant buffer.
    struct ConstantOffsets
    {
        uint32_t vertexFloats, fetch, booleans, loops, pixelFloats;
        bool ok;
    };
    // Offsets are relative to the current slot's share: they are what the
    // shaders index set 2 with. ArenaAt is where the CPU writes one.
    uint32_t Allocate(uint32_t bytes, ArenaKind kind);
    // The slot beginning a frame: its kept vertex windows are let go when
    // they had filled their part of the share (renderer_arena.cpp).
    void BeginKeptVertices();
    inline uint8_t* ArenaAt(uint32_t at) { return g.arenaMapped + g.arenaBase + at; }
    // How many dynamic offsets set 2 is bound with: the pixel constants', and
    // the vertex constants' after them, where each is a uniform block.
    inline uint32_t DynamicOffsets()
    {
        return (vk::pipeline::UniformPixelConstants() ? 1u : 0u) +
               (vk::pipeline::UniformVertexConstants() ? 1u : 0u);
    }
    // On the recorder: makes the draws DrawOp held back (vk::record::Joining).
    void MakeGatheredDraws();
    // Written by the recorder alone, read by the report.
    struct GatheredCounts
    {
        std::atomic<uint64_t> draws{ 0 }, alone{ 0 }, runs{ 0 }, inRuns{ 0 };
        static void Add(std::atomic<uint64_t>& counter, uint64_t n = 1)
        {
            counter.store(counter.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
        }
    };
    const GatheredCounts& Gathered();
    ConstantOffsets WriteConstants(const gpu::RegisterFile& r,
                                   const shader::Translation& program,
                                   const shader::Translation& pixelProgram,
                                   uint32_t lowestVertex, uint32_t highestVertex,
                                   uint32_t rectangles);
    // Where a draw is in the index and draw table streams (bindings.h).
    struct DrawPlace
    {
        uint32_t indices = 0;   // its first index, in bytes from the slot's base
        uint32_t table = 0;     // the dword its draw table starts at
        uint32_t slot = 0;      // its first entry there
        uint32_t entries = 0;   // how many it has: one for every 65,536 vertices it spans
        uint32_t base = 0;      // the guest index its first entry starts from
        const char* refused = nullptr;   // why it has no place, for Skip
    };
    // `entries` of the draw table for a draw whose index values, less `base`,
    // go up to `span`.
    DrawPlace PlaceInTable(uint32_t span, uint32_t base);
    // The place's entries, once the draw's record is in the arena and its
    // constants are (WriteConstants): with texel entries they hold what
    // `program` reads from them (bindings::kHeaderWords).
    void WriteDrawTable(const DrawPlace& place, uint32_t record, const shader::Translation& program);
    // The dwords of a draw table entry on this device.
    uint32_t TableWords();
    DrawPlace WriteIndices(uint32_t address, uint32_t count, bool wide,
                           uint32_t& lowest, uint32_t& highest);
    DrawPlace WriteRectangleIndices(uint32_t rectangles);

    // ---- renderer_pipelines.cpp ----
    // `compiling`, from a draw: under AsyncShaders a shader not built yet is
    // handed to the workers and the answer is null with *compiling set.
    // `made`: the module's form (shader::form); the shader is then found and
    // kept under FormKey(hash, made).
    const Shader* ShaderFor(shader::Type type, uint64_t hash, const uint32_t* code, size_t words,
                            bool* compiling = nullptr, uint32_t made = 0);
    VkPrimitiveTopology TopologyFor(uint32_t primitive);
    // Every piece of a pipeline's state, filled in for one key. A whole
    // pipeline takes all of it; each library takes the part that is its own.
    // Not copyable: its members point at each other.
    struct PipelineState
    {
        VkPipelineVertexInputStateCreateInfo input{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        VkPipelineDepthStencilStateCreateInfo depth{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        VkPipelineColorBlendAttachmentState attachment{};
        VkPipelineColorBlendStateCreateInfo blending{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        VkFormat colourFormat = VK_FORMAT_UNDEFINED;
        VkPipelineRenderingCreateInfoKHR rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR };
        explicit PipelineState(const PipelineKey& key);
        PipelineState(const PipelineState&) = delete;
        PipelineState& operator=(const PipelineState&) = delete;
    };

    // ---- renderer_libraries.cpp ----
    // Translates a shader and compiles it: module and, where the device has
    // them, its stage's pipeline library. Any thread.
    Shader BuildShader(shader::Type type, const uint32_t* code, size_t words, uint32_t made = 0);
    // A shader compiled since the title loaded it, moved into `out`; waits for
    // one still compiling. False if it was never handed over.
    bool TakePrepared(uint64_t hash, Shader& out);
    // A shader a draw needs now (AsyncShaders): true with it in `out` once a
    // worker has built it; else it is queued ahead of the workers' other
    // work, or being built, and `queued` says so -- false only where there
    // are no workers, and the caller builds it itself.
    bool DemandShader(shader::Type type, uint64_t hash, const uint32_t* code, size_t words, Shader& out,
                      bool& queued, uint32_t made = 0);
    // A pipeline linked from the two shaders' libraries and the state-only
    // ones, with an optimised link asked for in the background.
    VkPipeline LinkPipeline(const PipelineKey& key, const Shader& vertex, const Shader& pixel);
    // Puts the optimised links that have finished in place of the fast ones.
    void TakeOptimisedPipelines();
    // MW2_LEAN_VS: the pipeline of modules in a form (PipelineKey::forms),
    // drawn with only as its optimised link: null until that link is there.
    // `indices`, this draw's: the forms most is drawn without are linked first.
    VkPipeline FormPipeline(const PipelineKey& key, const Shader& vertex, const Shader& pixel, uint32_t indices);
    // Every finished frame, so the compiling waits while the world is drawn.
    void NoteFrame(bool world);
    extern std::mutex g_pipelinesMutex;
    void StartPreparing();
    void StopPreparing();
#ifdef MW2_SWITCH
    // The workers and the optimiser told to stop, their queues emptied, and
    // neither waited for: one that is in the driver's compiler goes on until
    // the process ends (vk::renderer::StopForClose).
    void LeavePreparing();
#endif
    void ReportPreparing();
    // The shaders handed over at load, those compiled and waiting for a draw,
    // and those let go of undrawn (vk::renderer::LevelLoading).
    void PreparedHeld(uint64_t& handed, uint64_t& ready, uint64_t& released);
    // MW2_SHADER_STATS=1: what each vertex shader was drawn for, to read beside
    // the driver's statistics for it. Noted on the ring consumer by every draw
    // that reaches the recorder; reported at the end of the run.
    void NoteVertexWeight(uint64_t vertexHash, const shader::Translation& program, uint32_t vertices);
    void ReportVertexWeight();
    // MW2_COUNT_PRIMITIVES=1: one draw that reached the recorder. `corners`
    // is its index count; `pixelStateChanged`, that its record's alpha test
    // or pixel texture handles are not those of the draw before.
    void NotePrimitives(VkPrimitiveTopology topology, uint32_t corners, uint32_t modeCntl, bool depthOnly,
                        bool joins, bool pixelStateChanged);
    void ReportPrimitives();

    // The pipeline of a draw the workers are compiling for, if it comes
    // within what the consumer may wait (renderer_pipelines.cpp).
    bool WaitForPipeline(const PipelineKey& key, VkPipeline& built);
    // The depth and stencil tests RB_DEPTHCONTROL asks for, as dynamic state.
    struct DepthTests
    {
        VkBool32 depthTest = VK_FALSE, depthWrite = VK_FALSE, stencilTest = VK_FALSE;
        VkCompareOp depthCompare = VK_COMPARE_OP_ALWAYS;
        VkStencilOpState front{}, back{};
    };
    DepthTests DepthTestsFor(uint32_t depthControl);
    // The culling and winding PA_SU_SC_MODE_CNTL asks for.
    void FacesFor(uint32_t modeCntl, VkCullModeFlags& cull, VkFrontFace& front);
    VkPipeline PipelineMade(const PipelineKey& key);
    VkPipeline EnsurePipeline(const PipelineKey& key, const Shader& vertex, const Shader& pixel,
                              bool* made = nullptr);
    // The pipeline of a draw that can wait for it (renderer_pipelines.cpp).
    VkPipeline PipelineWhenReady(const PipelineKey& key, uint32_t depthControl, uint32_t modeCntl,
                                 bool& compiling);
    void ReportAsyncPipelines();
    const char* ShaderCachePath();
    // A pipeline the run needed, for the next one's start (g.recorded); the
    // consumer's to call.
    void RecordPipeline(const Recorded& recorded);
    // Something the saver thread writes has changed: the recorded
    // pipelines, or what the driver's cache holds. Any thread.
    void NoteUnsaved();
    void WriteShaderCache();
    // Both written whole, once the threads that add to them have stopped.
    void SaveCachesAtEnd();
    void PrewarmFromCache();

    struct WarmupStats
    {
        uint32_t queued = 0;
        uint32_t completed = 0;
        uint32_t misses = 0;
        uint32_t lastCompileMs = 0;
        bool cutsceneActive = false;
        // The compile before the first frame the player asked for
        // (MW2_SHADER_PREWARM_ALL): how many pipelines it builds, how many it
        // has been through, and whether what it builds is kept for the next
        // run (vk::pipeline::CacheKept). Zero totals where there is none.
        uint32_t bootTotal = 0;
        uint32_t bootDone = 0;
        bool bootKept = false;
    };
    WarmupStats GetWarmupStats();
    void SetCutsceneActive(bool active);
    void StartWarmupScheduler();
    void StopWarmupScheduler();
    // Called by renderer_frame after each vkQueueSubmit so the warmup worker
    // can throttle pipeline compilation during active rendering.
    void NoteRenderSubmit();

    // ---- renderer_draw.cpp ----
    void ScissorOf(const gpu::RegisterFile& r, VkRect2D& scissor);

    // ---- renderer_diagnostics.cpp ----
    // MW2_ONLY_SHADER=<hex>[,<hex>] keeps only draws whose vertex or pixel shader
    // is named; MW2_SKIP_SHADER drops them. Naming the shader that paints a defect
    // is otherwise a bisection over four hundred of them.
    struct ShaderList
    {
        std::vector<uint64_t> hashes;
        explicit ShaderList(const char* variable);
        bool Names(uint64_t vertexHash, uint64_t pixelHash) const
        {
            for (uint64_t hash : hashes)
                if (hash == vertexHash || hash == pixelHash) return true;
            return false;
        }
    };
    const ShaderList& OnlyShaders();
    const ShaderList& SkipShaders();
    const ShaderList& TracedShaders();
    uint64_t TracePasses();
    bool DiagnoseHere();
    // What reads the finished frame back, decided before it is submitted,
    // because a frame read back has to be waited for.
    struct FrameReadBacks
    {
        bool dump = false, keep = false;
        bool Any() const { return dump || keep; }
    };
    FrameReadBacks PlanReadBacks();
    ResolveRing* ResolvedAt(const gpu::TextureFetch& fetch);
    void DestroyResolveVolume(Resolved& resolved);
    bool MakeResolveImage(Resolved& into, uint32_t width, uint32_t height, uint32_t scale, VkFormat format,
                          bool depth = false, bool exact = false, bool attachment = false);
    bool DumpingResolves();
    void DumpResolve(const Resolved& into, uint32_t destination, const TargetKey& from);
    // Copies the finished frame out, inside its own command buffer.
    void RecordReadBack(VkImage present);
    // The dumps and the flash recorder, once the frame has been submitted
    // and waited for.
    void ExamineFrame(bool worldDrawn, const FrameReadBacks& plan);
    void SummariseTargets();

    // ---- MW2_GPU_EXPERIMENT_AFTER (renderer_draw.cpp) ----
    // MW2_GPU_EXPERIMENT begins that many seconds into the run, counted from
    // ExperimentStart, instead of at the first draw; ExperimentFrame, at a
    // frame's start, begins it with that frame once the time has come and
    // says so once. Unset, one test of a flag a frame.
    void ExperimentStart();
    void ExperimentFrame();

    // ---- renderer_passtime.cpp ----
    // MW2_TIME_PASSES=<seconds>: from that far into the run, the GPU's time
    // over each rendering instance, by the target it draws into, and over the
    // work between them, by a timestamp at each end; written at the exit.
    // Off, each is one test of a flag.
    void StartPassTimes();
    void StopPassTimes();
    // At a slot's reuse, once its last submission is done.
    void PassTimesBegin(uint32_t slot);
    void PassTimesOpen(const Target& colour, uint32_t samples);
    void PassTimesClose();
    // Ahead of a pass, and at the end of a submission: what came since the last mark.
    void PassTimesBetween();
    // What came since the last mark, by a name of its own (printf's format).
    void PassTimesMark(const char* format, ...);
    // A draw of the pass open: whether the hardware tests its depth after its
    // pixel shader (it may discard and the draw writes depth or stencil), and
    // whether it does only for the alpha test's discard with the test off.
    void PassTimesNoteDraw(bool lateZ, bool lateForAlphaTestOff);
    // A draw of the pass open that reached the recorder, for MW2_TIME_DRAWS:
    // its vertex shader, the forms of its pipeline's shaders, whether it
    // writes no colour, its indices and the vertices they span; and what the
    // draw is, which the log says of the first draw of each group.
    struct DrawWhat
    {
        uint64_t pixelShader;
        uint32_t primitive;       // the title's primitive type
        uint32_t indexBits;       // 0 for a draw without indices, 16 or 32 as the title has them
        bool keptIndices;         // 16-bit indices drawn as they are, not as 32-bit
        uint32_t depthControl, blendControl, modeControl;
    };
    void PassTimesDraw(uint64_t vertexShader, uint32_t forms, bool depthOnly, uint32_t indices, uint32_t vertices,
                       const DrawWhat& what);
    // MW2_PLAY_TURN: the arm that draws from the next frame on. The table of
    // the frames counted so far is written first, so a table is one arm's.
    void PassTimesArm(const char* arm);
    // On the recorder, where it begins and ends a rendering instance
    // (MW2_TIME_STATS).
    void PassStatsBegin(VkCommandBuffer command);
    void PassStatsEnd(VkCommandBuffer command);
}
