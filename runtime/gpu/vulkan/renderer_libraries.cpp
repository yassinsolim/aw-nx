// Shaders compiled when the title loads them, and pipelines linked from them.
//
// On the console a shader is ready the moment the title loads it: the GPU runs
// the microcode as it is, and whatever it is drawn with -- blend, depth test,
// target -- is register state that costs nothing to change. Here a shader has
// to be compiled for the host GPU, and a Vulkan pipeline is both shaders plus
// that state; built at the first draw, it was ~12 ms of the frame, a stutter
// every time something new came on screen.
//
// So the work is split the way VK_EXT_graphics_pipeline_library allows, and
// done when the console does it:
//   - every shader the title makes while loading a level (shader_preload.cpp
//     hooks D3D's shader objects) is translated and compiled on a worker
//     thread, as a library for its stage -- pre-rasterisation for a vertex
//     shader, fragment shader for a pixel one. Nothing in either depends on
//     how it will be drawn: the render target formats live in the output
//     library (dynamic rendering), culling and the depth and stencil tests
//     are dynamic state;
//   - the input assembly and the output stage are libraries of state alone,
//     one per topology and one per blend, mask, formats and sample count --
//     no shader in them, cheap to make;
//   - a draw links the four, which takes well under a millisecond, and the
//     same four are linked again with link-time optimisation on a thread of
//     its own, the result taking the fast link's place when it is ready.
// A device without pipeline libraries gets whole pipelines, compiled at the
// first draw as before (renderer_pipelines.cpp).
#include "renderer_state.h"
#include "job_order.h"
#include "shader_build.h"
#include "../../crash.h"
#include "../../log.h"
#include "../../pacing_trace.h"

#include "../../platform.h"
#include "../../report.h"
#include "../../heap_owner.h"
#ifdef MW2_SWITCH
#include "../../switch/horizon.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef MW2_HAVE_VULKAN

namespace
{
    using namespace vk::renderer::detail;
    namespace order = vk::renderer::order;

    VkPipelineLayout Layout() { return static_cast<VkPipelineLayout>(vk::pipeline::Layout()); }

    VkPipeline InputLibrary(uint32_t topology)
    {
        auto found = g.inputLibraries.find(topology);
        if (found != g.inputLibraries.end()) return found->second;
        PipelineKey key;
        key.topology = topology;
        const PipelineState state(key);
        VkGraphicsPipelineCreateInfo info{};
        info.pVertexInputState = &state.input;
        info.pInputAssemblyState = &state.assembly;
        info.pDynamicState = &state.dynamic;
        return g.inputLibraries[topology] =
                   vk::shaders::MakeLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT,
                                            nullptr, info);
    }

    VkPipeline OutputLibrary(const PipelineKey& key)
    {
        const OutputKey output{ key.blendControl, key.colourMask, key.colourFormat,
                                key.depthFormat, key.samples };
        auto found = g.outputLibraries.find(output);
        if (found != g.outputLibraries.end()) return found->second;
        PipelineState state(key);
        VkGraphicsPipelineCreateInfo info{};
        info.pColorBlendState = &state.blending;
        info.pMultisampleState = &state.multisample;
        info.pDynamicState = &state.dynamic;
        return g.outputLibraries[output] =
                   vk::shaders::MakeLibrary(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT,
                                            nullptr, info, &state.rendering);
    }

    VkPipeline Link(const PipelineKey& key, const VkPipeline (&libraries)[4], bool optimise)
    {
        const heap::Owned owned(heap::kPipelines);
        VkPipelineLibraryCreateInfoKHR linked{ VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR };
        linked.libraryCount = 4;
        linked.pLibraries = libraries;
        VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        info.pNext = &linked;
        info.flags = optimise ? VK_PIPELINE_CREATE_LINK_TIME_OPTIMIZATION_BIT_EXT : 0;
        // On the link, not the libraries: the executables are the linked pipeline's.
        info.flags |= vk::pipeline::CaptureFlagsFor(key.vertexShader);
        info.layout = Layout();
        VkPipeline made = VK_NULL_HANDLE;
        int fromCache = -1;
        if (vk::pipeline::CreateGraphicsPipeline(&info, &made, &fromCache) != VK_SUCCESS) return VK_NULL_HANDLE;
        if (optimise) report::PipelineBuilt(fromCache);
        vk::pipeline::LogShaderStats((void*)made, key.vertexShader, key.pixelShader, key.forms);
        return made;
    }

    // The workers compile while the title loads and stand still while it
    // plays. They compile far more than a level draws with -- all 2156
    // shaders mp_afghan loads, against the 278 its route draws -- and on a
    // cold driver cache that is 17 s of CPU. Running into play, even at idle
    // priority, it slowed the title itself (47 frames it presented late in a
    // minute; the cores, their clocks and caches are shared). A shader wanted
    // in play before a worker reached it is compiled at the draw, as it was
    // before; a warm cache makes the whole load's worth half a second.
    std::atomic<int64_t> g_lastWorldFrame{ 0 };
    std::atomic<uint32_t> g_worldRun{ 0 };
    int64_t Now()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    bool Playing()
    {
        return g_worldRun.load(std::memory_order_relaxed) >= 30 &&
               Now() - g_lastWorldFrame.load(std::memory_order_relaxed) < 500;
    }
    // When the title last opened a level's _load fastfile (LevelLoading), until
    // that level's world is drawn: a level is loading. The world drawn as the
    // fastfile is opened is the level before, or the lobby's room, so it is
    // a run of world frames begun after the load began that ends it
    // (NoteFrame). A load that came to nothing, a player gone back to the
    // lobby, is over after 3 minutes (the longest loads are 60 s).
    std::atomic<int64_t> g_levelLoadBegan{ 0 };
    std::atomic<int64_t> g_worldRunBegan{ 0 };
    bool Loading()
    {
        const int64_t began = g_levelLoadBegan.load(std::memory_order_relaxed);
        return began != 0 && Now() - began < 180000;
    }
    // The room Advanced Warfare's multiplayer menus are drawn over
    // (mp_vlobby_room) is a level by its frames: the world is drawn, 570
    // draws a frame, for as long as the player is in the menus, the lobby
    // or a class's set-up. From the time the title opens that room's
    // fastfiles (LobbyLoading) until it opens a level's _load.
    std::atomic<bool> g_lobby{ false };
    // Checked again this often while play holds the work back.
    constexpr auto kRecheck = std::chrono::milliseconds(100);

    void Lower() { platform::LowerThreadPriority(); }

    // The libraries built, by whether the driver found them in the cache:
    // it does not say, it compiled the shader, it found it.
    std::atomic<uint64_t> g_fromCache[3]{};

    // Fast links whose optimised link is queued or being made: the workers
    // take no form meanwhile (job_order.h's Next).
    std::atomic<uint32_t> g_fastLinksWaiting{ 0 };

    // The shaders handed over at load. The consumer thread takes them out;
    // the workers put them in; PrepareShader queues them from the title's
    // loader thread.
    struct Preparing
    {
        struct Job
        {
            shader::Type type;
            uint64_t hash;
            std::vector<uint32_t> code;
            bool demanded = false;   // a draw waits for it (DemandShader): first in the queue
            uint32_t made = 0;       // the module's form (shader::form); `hash` is then its FormKey

            // Where it stands in the queue (job_order.h): a form behind every
            // shader a draw waits for, and both ahead of the load's.
            order::Rank Rank() const
            {
                return !demanded ? order::Rank::Prepared : made ? order::Rank::Form : order::Rank::Drawn;
            }
        };
        std::mutex lock;
        std::condition_variable work, done;
        std::deque<Job> jobs;
        std::unordered_set<uint64_t> known;      // every shader queued or built
        std::unordered_set<uint64_t> busy;       // being compiled now
        std::unordered_map<uint64_t, Shader> ready;
        std::vector<std::thread> workers;
        bool running = false, stopped = false;
        uint64_t handed = 0, compiled = 0, taken = 0, waited = 0, stolen = 0, released = 0;
        uint64_t compileMicroseconds = 0, waitMicroseconds = 0;
        uint64_t compiledInPlay = 0;
        // Draws' shaders: in the queue now, asked for, built and how long that took.
        uint64_t demanded = 0, demandedAsked = 0, demandedBuilt = 0, demandedMicroseconds = 0;
        int64_t drainedAt = 0;
    } p;

    void Work()
    {
        crash::RegisterThread("shader compiler");
        Lower();
        std::unique_lock lock(p.lock);
        while (true)
        {
            // In play only the shaders draws wait for, a form only once no
            // fast link waits for its optimised link (job_order.h).
            const auto rank = [](const Preparing::Job& queued) { return queued.Rank(); };
            const auto next = [&] {
                return order::Next(p.jobs, rank, Playing(), g_fastLinksWaiting.load(std::memory_order_relaxed));
            };
            p.work.wait_for(lock, kRecheck, [&] { return next() != p.jobs.end() || !p.running; });
            if (!p.running) return;
            const auto taken = next();
            if (taken == p.jobs.end()) continue;
            Preparing::Job job = std::move(*taken);
            p.jobs.erase(taken);
            if (job.demanded) p.demanded--;
            p.busy.insert(job.hash);
            lock.unlock();
            const auto from = std::chrono::steady_clock::now();
            Shader built = BuildShader(job.type, job.code.data(), job.code.size(), job.made);
            const uint64_t took = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - from).count());
            lock.lock();
            p.compileMicroseconds += took;
            p.compiled++;
            if (job.demanded) { p.demandedBuilt++; p.demandedMicroseconds += took; }
            if (Playing()) p.compiledInPlay++;
            if (p.jobs.empty()) p.drainedAt = pacing::Microseconds();
            p.busy.erase(job.hash);
            p.ready.emplace(job.hash, std::move(built));
            p.done.notify_all();
        }
    }

    // The optimised links, made on a thread of their own and taken up by the
    // consumer between draws.
    struct Optimising
    {
        struct Job
        {
            PipelineKey key;
            VkPipeline libraries[4];
            // When it was asked for: how long a fast link drew before its
            // optimised one replaced it (ReportPreparing).
            std::chrono::steady_clock::time_point asked = std::chrono::steady_clock::now();

            // A form's pipeline after every fast link's (job_order.h).
            order::Rank Rank() const { return key.forms ? order::Rank::Form : order::Rank::Drawn; }
        };
        std::mutex lock;
        std::condition_variable work;
        std::deque<Job> jobs;
        std::vector<std::pair<PipelineKey, VkPipeline>> finished;
        std::atomic<bool> anyFinished{ false };
        std::thread worker;
        bool running = false;
        // Forms' links in `jobs` or being made. No more than kFormsHanded: the
        // rest wait with the consumer, which hands over the heaviest next.
        std::atomic<uint32_t> formsHanded{ 0 };
        // The fast links' optimised links: how many replaced one, and how long
        // the fast link was drawn with until then, in all and at the most.
        uint64_t links = 0, linkWaitMicroseconds = 0, linkWaitLongest = 0;
    } o;
    constexpr uint32_t kFormsHanded = 2;

    void Optimise()
    {
        crash::RegisterThread("pipeline optimiser");
        // Unlike the shader workers it keeps going in play, one thread on the
        // CPU time nothing else wants: fast-linked pipelines draw as well as
        // optimised ones in the multiplayer, but cost the campaign's heavier
        // shaders enough GPU time to lose frames on trainer. It only has the
        // pipelines actually drawn with to do, a few hundred a level.
        platform::IdleThreadPriority();
#ifdef MW2_SWITCH
        constexpr bool kColourless = true;
#else
        constexpr bool kColourless = false;
#endif
        bool sharing = false;
        std::unique_lock lock(o.lock);
        while (true)
        {
            o.work.wait(lock, [] { return !o.jobs.empty() || !o.running; });
            if (!o.running) return;
            const Optimising::Job job = o.jobs.front();
            o.jobs.pop_front();
            lock.unlock();
            if (const bool late = order::TakesItsShare(job.Rank(), std::chrono::steady_clock::now() - job.asked,
                                                       kColourless); late != sharing)
            {
                sharing = late;
                late ? platform::GuestThreadPriority() : platform::IdleThreadPriority();
            }
            const VkPipeline optimised = Link(job.key, job.libraries, true);
            if (job.Rank() == order::Rank::Drawn) g_fastLinksWaiting.fetch_sub(1, std::memory_order_relaxed);
            else o.formsHanded.fetch_sub(1, std::memory_order_relaxed);
            lock.lock();
            if (optimised)
            {
                o.finished.emplace_back(job.key, optimised);
                o.anyFinished.store(true, std::memory_order_release);
                if (job.Rank() == order::Rank::Drawn)
                {
                    const uint64_t waited = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - job.asked).count());
                    o.links++;
                    o.linkWaitMicroseconds += waited;
                    o.linkWaitLongest = std::max(o.linkWaitLongest, waited);
                }
            }
        }
    }

    // Empties the optimiser's queue (o.lock held): the fast links in it no
    // longer wait, so the workers do not hold forms back for them, and the
    // forms in it are no longer handed over.
    void ClearOptimising()
    {
        for (const Optimising::Job& job : o.jobs)
            (job.Rank() == order::Rank::Drawn ? g_fastLinksWaiting : o.formsHanded).fetch_sub(1, std::memory_order_relaxed);
        o.jobs.clear();
    }
}

namespace vk::renderer::detail
{
    Shader BuildShader(shader::Type type, const uint32_t* code, size_t words, uint32_t made)
    {
        // The launcher built every shader the same way before the game first
        // ran, into the pipeline cache this one starts with (shader_build.h).
        // One a diagnostic names (MW2_SHADER_IR_FOR) is compiled with what
        // the driver made of it kept, and that is logged.
        const uint64_t named = vk::pipeline::ShaderStats() ? vk::renderer::ShaderHash(code, words) : 0;
        const uint32_t capture = named && vk::pipeline::CaptureShader(named) ? vk::pipeline::CaptureFlags() : 0;
        vk::shaders::Built built = vk::shaders::Build(type, code, words, g.shadowScale > 1, g.depthFormat, made,
                                                      capture);
        if (capture && built.library)
            vk::pipeline::LogShaderStats((void*)built.library, type == shader::Type::Vertex ? named : 0,
                                         type == shader::Type::Pixel ? named : 0, made);
        if (built.library)
        {
            g_fromCache[built.fromCache + 1].fetch_add(1, std::memory_order_relaxed);
            report::ShaderBuilt(built.fromCache);
        }
        Shader entry;
        entry.type = type;
        entry.made = made;
        if (!made) entry.code.assign(code, code + words);
        entry.translation = std::move(built.translation);
        entry.module = built.module;
        entry.library = built.library;
        entry.noAlphaTestLibrary = built.noAlphaTestLibrary;
        return entry;
    }

    bool TakePrepared(uint64_t hash, Shader& out)
    {
        std::unique_lock lock(p.lock);
        if (!p.known.insert(hash).second)
        {
            // Still in the queue: the draw needs it now, and compiling it here
            // is sooner than waiting for a worker to reach it.
            for (auto job = p.jobs.begin(); job != p.jobs.end(); ++job)
                if (job->hash == hash)
                {
                    p.jobs.erase(job);
                    p.stolen++;
                    return false;
                }
            if (p.busy.count(hash))
            {
                const auto from = std::chrono::steady_clock::now();
                p.done.wait(lock, [&] { return !p.busy.count(hash); });
                p.waitMicroseconds += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - from).count());
                p.waited++;
            }
        }
        auto found = p.ready.find(hash);
        if (found == p.ready.end()) return false;
        out = std::move(found->second);
        p.ready.erase(found);
        p.taken++;
        return true;
    }

    bool DemandShader(shader::Type type, uint64_t hash, const uint32_t* code, size_t words, Shader& out,
                      bool& queued, uint32_t made)
    {
        std::lock_guard lock(p.lock);
        queued = false;
        if (!p.running || p.workers.empty()) return false;
        auto found = p.ready.find(hash);
        if (found != p.ready.end())
        {
            out = std::move(found->second);
            p.ready.erase(found);
            p.taken++;
            return true;
        }
        queued = true;
        if (p.busy.count(hash)) return false;
        // The shader a draw asked for last ahead of all, a form behind every
        // shader a draw waits for (job_order.h).
        const auto rank = [](const Preparing::Job& job) { return job.Rank(); };
        for (auto job = p.jobs.begin(); job != p.jobs.end(); ++job)
        {
            if (job->hash != hash) continue;
            if (!job->demanded)
            {
                Preparing::Job moved = std::move(*job);
                p.jobs.erase(job);
                moved.demanded = true;
                order::Enqueue(p.jobs, std::move(moved), rank, true);
                p.demanded++;
                p.demandedAsked++;
                p.work.notify_one();
            }
            return false;
        }
        p.known.insert(hash);
        order::Enqueue(p.jobs, Preparing::Job{ type, hash, std::vector<uint32_t>(code, code + words), true, made },
                       rank, !made);
        p.demanded++;
        p.demandedAsked++;
        p.work.notify_one();
        return false;
    }

    VkPipeline LinkPipeline(const PipelineKey& key, const Shader& vertex, const Shader& pixel)
    {
        const VkPipeline input = InputLibrary(key.topology);
        const VkPipeline output = OutputLibrary(key);
        const VkPipeline fragment = key.noAlphaTest ? pixel.noAlphaTestLibrary : pixel.library;
        if (!input || !output || !fragment) return VK_NULL_HANDLE;
        const VkPipeline libraries[4] = { input, vertex.library, fragment, output };
        const VkPipeline linked = Link(key, libraries, false);
        if (!linked) return VK_NULL_HANDLE;
        g.pipelinesLinked++;
        std::lock_guard lock(o.lock);
        if (o.running)
        {
            Optimising::Job job{ key, {} };
            std::copy(std::begin(libraries), std::end(libraries), job.libraries);
            if (job.Rank() == order::Rank::Drawn) g_fastLinksWaiting.fetch_add(1, std::memory_order_relaxed);
            // Ahead of every form's pipeline: this link is drawn with until then.
            order::Enqueue(o.jobs, std::move(job), [](const Optimising::Job& queued) { return queued.Rank(); },
                           false);
            o.work.notify_one();
        }
        return linked;
    }

    // A pipeline of modules in a form is never fast-linked. On the console
    // NVK's fast link of Atlas's foliage drew most of its leaves away: in
    // the turns of MW2_LEAN_VS's arms the trees by the grave were gone and
    // their draws took a third of the time, the same in a form without the
    // window transform alone, whose outputs are the base module's; and the
    // draws were whole again from the frame the optimiser's link of the same
    // pipeline took its place, minutes later (December 2026). A fast link's
    // pixel shader there is the fragment library's, which the driver had
    // compiled with every colour write taken out (job_order.h). The modules
    // that fit everything are drawn with optimised links (the warm-up's and
    // the optimiser's), so the draw keeps those until a form's is there, and
    // a form's link waits behind every fast link that is drawn with, and
    // behind the forms more is drawn without (order::Heaviest).
    VkPipeline FormPipeline(const PipelineKey& key, const Shader& vertex, const Shader& pixel, uint32_t indices)
    {
        TakeOptimisedPipelines();
        if (const VkPipeline made = PipelineMade(key)) return made;
        const auto [asked, first] = g.formsAsked.try_emplace(key);
        State::FormAsked& form = asked->second;
        if (first)
        {
            const VkPipeline input = InputLibrary(key.topology);
            const VkPipeline output = OutputLibrary(key);
            const VkPipeline fragment = key.noAlphaTest ? pixel.noAlphaTestLibrary : pixel.library;
            const VkPipeline libraries[4] = { input, vertex.library, fragment, output };
            std::copy(std::begin(libraries), std::end(libraries), form.libraries);
            form.handed = !input || !output || !fragment || !vertex.library;
        }
        if (form.handed) return VK_NULL_HANDLE;
        form.indices += indices;
        if (o.formsHanded.load(std::memory_order_relaxed) >= kFormsHanded) return VK_NULL_HANDLE;
        const auto next = order::Heaviest(g.formsAsked);
        Optimising::Job job{ next->first, {} };
        std::copy(std::begin(next->second.libraries), std::end(next->second.libraries), job.libraries);
        next->second.handed = true;
        std::lock_guard lock(o.lock);
        if (o.running)
        {
            o.formsHanded.fetch_add(1, std::memory_order_relaxed);
            order::Enqueue(o.jobs, std::move(job), [](const Optimising::Job& queued) { return queued.Rank(); },
                           false);
            o.work.notify_one();
        }
        return VK_NULL_HANDLE;
    }

    void TakeOptimisedPipelines()
    {
        if (!o.anyFinished.load(std::memory_order_acquire)) return;
        std::vector<std::pair<PipelineKey, VkPipeline>> finished;
        {
            std::lock_guard lock(o.lock);
            finished.swap(o.finished);
            o.anyFinished.store(false, std::memory_order_relaxed);
        }
        std::lock_guard lock(g_pipelinesMutex);
        for (auto& [key, optimised] : finished)
        {
            auto found = g.pipelines.find(key);
            // A form's pipeline is there only as its optimised link.
            if (found == g.pipelines.end() && key.forms)
            {
                g.pipelines.emplace(key, optimised);
                g.formPipelines++;
                continue;
            }
            if (found == g.pipelines.end() || !found->second)
            {
                g.replacedPipelines.push_back(optimised);
                continue;
            }
            g.replacedPipelines.push_back(found->second);
            found->second = optimised;
            g.pipelinesOptimised++;
        }
    }

    void NoteFrame(bool world)
    {
        if (!world) return;
        const int64_t now = Now();
        // Half a second without the world is a loading screen or a menu.
        if (now - g_lastWorldFrame.load(std::memory_order_relaxed) >= 500)
        {
            g_worldRun.store(0, std::memory_order_relaxed);
            g_worldRunBegan.store(now, std::memory_order_relaxed);
        }
        const uint32_t run = g_worldRun.fetch_add(1, std::memory_order_relaxed) + 1;
        g_lastWorldFrame.store(now, std::memory_order_relaxed);
        // The level that was loading is drawn: a run of the world begun
        // after its load began, and long enough to be play (Playing). The
        // frames of the level before, or of the lobby's room, drawn while the
        // title opened the next level's fastfile, ended a load that had only
        // begun, and the loading screen after them was a menu to the cache's
        // writes.
        const int64_t loadBegan = g_levelLoadBegan.load(std::memory_order_relaxed);
        if (loadBegan && run >= 30 && g_worldRunBegan.load(std::memory_order_relaxed) >= loadBegan)
            g_levelLoadBegan.store(0, std::memory_order_relaxed);
    }

    void StartPreparing()
    {
        {
            std::lock_guard lock(p.lock);
            p.running = true;
        }
        const unsigned threads = [] {
#ifdef MW2_SWITCH
            // Under the title's threads (Lower), so as many as leave it a
            // core: they compile in the time it leaves, and in play only the
            // shaders its draws are waiting for (AsyncShaders).
            if (const uint32_t cores = platform::CoreCount(platform::ThreadAffinityRole::SpareCore))
                return std::clamp(cores - 1, 1u, 3u);
#endif
            return std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u);
        }();
        for (unsigned i = 0; i < threads; i++) p.workers.emplace_back(Work);
        if (vk::pipeline::PipelineLibraries())
        {
            std::lock_guard lock(o.lock);
            o.running = true;
            o.worker = std::thread(Optimise);
            LOGI("renderer: shaders are compiled as the title loads them, on %u thread%s; pipelines"
                 " are linked from them at the draw and optimised in the background", threads,
                 threads == 1 ? "" : "s");
        }
        else
        {
            LOGI("renderer: monolithic mode; shaders are pre-compiled as the title loads them, on %u worker thread%s",
                 threads, threads == 1 ? "" : "s");
        }
    }

    void StopPreparing()
    {
        {
            std::lock_guard lock(p.lock);
            p.running = false;
            p.stopped = true;
            p.jobs.clear();
            p.work.notify_all();
        }
        for (std::thread& worker : p.workers) worker.join();
        p.workers.clear();
        {
            std::lock_guard lock(o.lock);
            o.running = false;
            ClearOptimising();
            o.work.notify_all();
        }
        if (o.worker.joinable()) o.worker.join();
        for (auto& [key, pipeline] : o.finished) g.replacedPipelines.push_back(pipeline);
        o.finished.clear();
        for (auto& [hash, shader] : p.ready)
        {
            if (shader.library) vkDestroyPipeline(g.device, shader.library, nullptr);
            if (shader.noAlphaTestLibrary) vkDestroyPipeline(g.device, shader.noAlphaTestLibrary, nullptr);
            if (shader.module) vkDestroyShaderModule(g.device, shader.module, nullptr);
        }
        p.ready.clear();
    }

#ifdef MW2_SWITCH
    void LeavePreparing()
    {
        {
            std::lock_guard lock(p.lock);
            p.running = false;
            p.stopped = true;
            p.jobs.clear();
            p.work.notify_all();
        }
        std::lock_guard lock(o.lock);
        o.running = false;
        ClearOptimising();
        o.work.notify_all();
    }
#endif

    void ReportPreparing()
    {
        std::lock_guard lock(p.lock);
        if (!p.handed && !g.pipelinesLinked) return;
        LOGI("renderer: %llu shaders handed over at load, %llu compiled on the workers in %llu ms;"
             " %llu of them drawn with, %llu waited for (%llu ms), %llu compiled at the draw"
             " instead of in the queue, %llu never handed over",
             (unsigned long long)p.handed, (unsigned long long)p.compiled,
             (unsigned long long)(p.compileMicroseconds / 1000), (unsigned long long)p.taken,
             (unsigned long long)p.waited, (unsigned long long)(p.waitMicroseconds / 1000),
             (unsigned long long)p.stolen,
             (unsigned long long)(g.shadersBuiltAtDraw - p.stolen));
        LOGI("renderer: %llu shader libraries out of the pipeline cache, %llu compiled by the driver, %llu it did"
             " not say which", (unsigned long long)g_fromCache[2].load(), (unsigned long long)g_fromCache[1].load(),
             (unsigned long long)g_fromCache[0].load());
        LOGI("renderer: %llu of the workers' shaders finished during play; their queue last"
             " ran dry at %.1f s", (unsigned long long)p.compiledInPlay, double(p.drainedAt) / 1e6);
        if (p.demandedAsked)
            LOGI("renderer: %llu shaders asked for by draws compiled on the workers, %llu built in %llu ms"
                 " (%.1f ms each); %llu draws skipped while they were",
                 (unsigned long long)p.demandedAsked, (unsigned long long)p.demandedBuilt,
                 (unsigned long long)(p.demandedMicroseconds / 1000),
                 p.demandedBuilt ? double(p.demandedMicroseconds) / 1000.0 / double(p.demandedBuilt) : 0.0,
                 (unsigned long long)g.drawsAwaitingShaders);
        uint64_t links = 0, linkWait = 0, linkWaitLongest = 0;
        {
            std::lock_guard optimising(o.lock);
            links = o.links;
            linkWait = o.linkWaitMicroseconds;
            linkWaitLongest = o.linkWaitLongest;
        }
        // How long a fast link was drawn with: on the console a while it wrote
        // no colour (job_order.h).
        LOGI("renderer: %llu pipelines linked from libraries, %llu replaced by an optimised link, the fast link drawn"
             " %.0f ms on average and %.0f ms at the most until then; %llu of modules in a form (MW2_LEAN_VS)"
             " optimised, of %llu asked for", (unsigned long long)g.pipelinesLinked,
             (unsigned long long)g.pipelinesOptimised, links ? double(linkWait) / 1000.0 / double(links) : 0.0,
             double(linkWaitLongest) / 1000.0, (unsigned long long)g.formPipelines,
             (unsigned long long)g.formsAsked.size());
    }

    void PreparedHeld(uint64_t& handed, uint64_t& ready, uint64_t& released)
    {
        std::lock_guard lock(p.lock);
        handed = p.handed;
        ready = p.ready.size();
        released = p.released;
    }
}

void vk::renderer::PrepareShader(bool pixel, const uint32_t* code, size_t words)
{
    if (!code || !words) return;
    const uint64_t hash = ShaderHash(code, words);
    std::lock_guard lock(p.lock);
    // Before the renderer is up the job waits in the queue: the title loads
    // its first zones -- the menus, the common materials -- before then.
    if (p.stopped || !p.known.insert(hash).second) return;
    p.jobs.push_back({ pixel ? shader::Type::Pixel : shader::Type::Vertex, hash,
                       std::vector<uint32_t>(code, code + words) });
    p.handed++;
    p.work.notify_one();
}

void vk::renderer::LevelLoading()
{
    // A level is loading, to the cache's writes (vk::pipeline::InALevel),
    // and the lobby's room is left.
    g_lobby.store(false, std::memory_order_relaxed);
    g_levelLoadBegan.store(Now(), std::memory_order_relaxed);
    // MW2_RELEASE_PREPARED=1: the shaders compiled at earlier loads and not
    // drawn with since are let go of as the next level loads. Off everywhere.
    // While such a shader held its module and its SPIR-V it was 70 KB, and
    // letting go of them was what kept a session of several levels on the
    // Switch alive (2 Dec 2026). It is 8 KB now (vk::shaders::Build), and
    // seven maps in one launch from a warm cache (3 Dec) had 939 to 472 MB
    // free as each level began to load with them kept against 957 to 533
    // without, 257 MB at the least in play against 328, a 64 MB piece to be
    // had throughout either way. One let go of and drawn with after all is
    // compiled when a draw asks, and its draws are skipped meanwhile: 1,226
    // such shaders and 521,142 draws with it on against 668 and 200,617.
    static const bool release = env::Number("MW2_RELEASE_PREPARED", 0) != 0;
    if (!release) return;
    // One level's load opens its _load fastfile more than once.
    static std::atomic<int64_t> last{ INT64_MIN / 2 };
    const int64_t now = Now();
    if (now - last.load(std::memory_order_relaxed) < 30000) return;
    last.store(now, std::memory_order_relaxed);

    std::vector<Shader> undrawn;
    {
        std::lock_guard lock(p.lock);
        if (p.stopped) return;
        undrawn.reserve(p.ready.size());
        // Their hashes stay known: one loaded again is not compiled again, and
        // one drawn after all is compiled at its draw.
        for (auto& [hash, shader] : p.ready) undrawn.push_back(std::move(shader));
        p.ready.clear();
        p.released += undrawn.size();
    }
    if (undrawn.empty()) return;
#ifdef MW2_SWITCH
    const uint64_t before = horizon::HeapFree();
#endif
    // Never drawn with, so never in a command buffer: nothing waits on them.
    for (Shader& shader : undrawn)
    {
        if (shader.library) vkDestroyPipeline(g.device, shader.library, nullptr);
        if (shader.noAlphaTestLibrary) vkDestroyPipeline(g.device, shader.noAlphaTestLibrary, nullptr);
        if (shader.module) vkDestroyShaderModule(g.device, shader.module, nullptr);
    }
    const size_t count = undrawn.size();
    undrawn.clear();
    undrawn.shrink_to_fit();
#ifdef MW2_SWITCH
    LOGI("renderer: a level loads; %zu shaders compiled at earlier loads and never drawn with let go of, the heap"
         " %llu MB free before, %llu MB after", count, (unsigned long long)(before >> 20),
         (unsigned long long)(horizon::HeapFree() >> 20));
#else
    LOGI("renderer: a level loads; %zu shaders compiled at earlier loads and never drawn with let go of", count);
#endif
}

void vk::renderer::LobbyLoading()
{
    g_levelLoadBegan.store(0, std::memory_order_relaxed);
    g_lobby.store(true, std::memory_order_relaxed);
}

bool vk::pipeline::InALevel() { return !g_lobby.load(std::memory_order_relaxed) && (Playing() || Loading()); }

#else

void vk::renderer::PrepareShader(bool, const uint32_t*, size_t) {}
void vk::renderer::LevelLoading() {}
void vk::renderer::LobbyLoading() {}

#endif  // MW2_HAVE_VULKAN
