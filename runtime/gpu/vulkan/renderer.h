#pragma once
#include <cstdint>
#include <cstddef>
#include <string>

namespace gpu { struct RegisterFile; }

// The draw path: register file in, Vulkan out.
//
// A PM4 draw packet says only "go": everything it draws with is whatever the
// register file holds at that moment, so this takes the register file plus the
// handful of things the packet carries, and issues the draw.
//
// It builds an image per EDRAM surface rather than an emulation of EDRAM
// (docs/rendering.md): a resolve copies a surface out to an image a later fetch
// binds, clears it if the resolve asks, and the title's own clear idiom is
// answered with clears of the images it names.
namespace vk::renderer
{
    bool Initialise();
    void Shutdown();
#ifdef MW2_SWITCH
    // Shutdown's first half and no more (gpu::StopForClose): the recorder,
    // the pipeline threads and the cache saver stopped, the GPU's last work
    // waited for, the run's own lines logged, the shader list written. The
    // shader workers are told to stop and not waited for; no object goes
    // but the two timers' query pools. What comes back: the milliseconds
    // the threads and the list took.
    struct Stopped
    {
        uint32_t threadsMs = 0, shaderListMs = 0;
    };
    Stopped StopForClose();
    // After StopForClose, when the heap has no piece for the pipeline cache's
    // copy (vk::pipeline::SaveCacheAtEnd): the frame arena, which nothing
    // reads or writes any more, goes back to the heap -- its views, its
    // buffer, its memory, and what the driver keeps of freed memory.
    void FreeArenaAtClose();
#endif
    bool Ready();

    // A player's start draws only with every shader of the game compiled
    // before it, by the launcher (shader_marker.h). Asked before Initialise,
    // which checks the launcher's marker against the device and scale it
    // settles on; CompiledShaders then says whether they match, and if not
    // why, and which device the run draws on (pipeline.h's DeviceId).
    void CheckCompiledShaders(const std::string& gameFolder);
    bool CompiledShaders(std::string& why, std::string& device);

    // The name a shader goes by here: FNV-1a over its microcode dwords, as the
    // command stream loads them.
    inline uint64_t ShaderHash(const uint32_t* code, size_t words)
    {
        uint64_t hash = 1469598103934665603ull;
        for (size_t i = 0; i < words; i++) { hash ^= code[i]; hash *= 1099511628211ull; }
        return hash;
    }

    // The title made a shader object over this microcode while loading a
    // level (shader_preload.cpp): it is translated and compiled on a worker
    // thread now, so its first draw finds it ready. Any thread; returns at once.
    void PrepareShader(bool pixel, const uint32_t* code, size_t words);

    // The game is going out of sight and may not come back: what the run
    // has recorded and compiled since the last save is written now (the
    // pipelines' list and the driver's cache; renderer_pipelines.cpp). Any
    // thread; nothing to do before Initialise or after Shutdown.
    void SaveCaches();

    // The title has begun loading a level (kernel/files.cpp, at its _load
    // fastfile; a level played again counts). Any thread.
    void LevelLoading();

    // What the renderer keeps of what it has made, for the heartbeat's line
    // about who holds the heap (switch/crash_switch.cpp): the shaders handed
    // over at load, those compiled and not drawn with yet, those let go of
    // undrawn (LevelLoading), those drawn with, and the pipelines, with the
    // fast links an optimised one replaced. Any thread.
    struct Held
    {
        uint64_t handed = 0, prepared = 0, released = 0, shaders = 0, pipelines = 0, replaced = 0;
    };
    Held HeldNow();

    // The pipelines draws and the warm-up have asked the workers for so far,
    // the ones the driver has built, and how long the oldest build under way
    // has taken (0: none is): for the log's line about a window that has had
    // no frame for a while (gpu::WatchFrames). Any thread.
    void PipelineWork(uint32_t& asked, uint32_t& built, uint64_t& longestBuildingMs);

    // What the draw packet carries that the register file does not.
    struct DrawCall
    {
        uint32_t primitive = 0;
        uint32_t indexCount = 0;
        bool indexed = false;
        bool index32 = false;
        uint32_t indexAddress = 0;         // guest virtual, already resolved

        // A hash of each, so a shader is translated and compiled once.
        const uint32_t* vertexCode = nullptr;
        size_t vertexWords = 0;
        uint64_t vertexHash = 0;
        const uint32_t* pixelCode = nullptr;
        size_t pixelWords = 0;
        uint64_t pixelHash = 0;
    };

    void Draw(const gpu::RegisterFile& registers, const DrawCall& call);

    // A draw issued in copy mode: copy the colour or depth target where the
    // copy registers say it goes.
    void Resolve(const gpu::RegisterFile& registers);

    // The swap packet: the frame is what was resolved to this front buffer.
    // `deliver` is CollectOcclusionQueries', for the counts the GPU finishes
    // while the frame waits for the display.
    void Swap(uint32_t frontBuffer, void (*deliver)(uint32_t tag, uint64_t samples));

    // The title's own occlusion query, bracketed by two EVENT_WRITE_ZPD events.
    // Everything drawn between the two is counted. The count is ready when the
    // GPU has got there, as on the console, where the title polls the record
    // the GPU writes: EndOcclusionQuery answers at once only when there is
    // nothing to count; otherwise the bracket goes out with the frame's
    // submission, and CollectOcclusionQueries hands the count, with `tag`, to
    // `deliver` once the GPU has finished.
    void BeginOcclusionQuery();
    bool EndOcclusionQuery(uint32_t tag, uint64_t& samples);
    void CollectOcclusionQueries(void (*deliver)(uint32_t tag, uint64_t samples));

    // F7, or Y on the pad during a flash hunt: somebody saw a flash. Logged at
    // once; the frames kept before it are written at the next present
    // (MW2_FLASH_FRAMES, MW2_FLASH_DIR). `how` names the key.
    void FlashSeen(const char* how);

    // The last submission the GPU has finished, for what keeps copies the GPU
    // reads (gpu/memory_watch.h).
    uint64_t CompletedSubmission();

    // The command stream is about to write [physical, physical + size) -- the
    // image pool's copy, at its draw. A texture a draw of the submission being
    // recorded already samples must not be re-read after the write, because
    // the refresh before a submit stages for every draw in it: those draws
    // would sample memory written after them. So such a submission goes now.
    void BeforeStreamWrite(uint32_t physical, uint32_t size);

    // The command processor is about to tell the title that the work before
    // this point has finished -- an end-of-pipe event's write, D3D's fence
    // among them, or anything it writes once it has waited for the GPU to go
    // idle. Once told, the title may free what those draws read and put
    // something else there; the console's GPU had read it by then. So every
    // read of guest memory owed to the draws so far is made now
    // (vk::textures::EndSegment), and nothing read later reaches them.
    void BeforeCompletion();

    // The ring consumer has nothing to read: what is queued for the recorder
    // thread is made now rather than left to gather (recorder.h).
    void Idle();

    void Report();
}
