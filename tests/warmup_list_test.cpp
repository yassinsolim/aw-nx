// The warm-up of a previous run's recorded pipelines and the Switch's heap: the
// renderer's own warm-up (runtime/gpu/vulkan/renderer_pipelines.cpp, compiled
// here as the Switch compiles it) fed lists the check writes, against a driver
// and a heap made here. The heap is a number; asking it counts, and takes the
// time a walk of the real one takes divided by fifty (100 us for 5 ms), with
// the lock the warm-up holds at that moment held for as long.
//
// v0.3.1's first draft asked the heap before every record of the list. A
// player's list of 31,402 records, 2,861 pipelines among them, was 31,387
// walks and three minutes of every start (4 Dec 2026); the lists the port had
// been tested with are a tenth as long. Each of these fails on that draft:
//
//   there   31,000 records for 16 pipelines, 15 of them built before the
//           queue starts (the start builds the list's first 15 itself): the
//           heap is asked once, for the one pipeline that is built, and the
//           queue is through in well under a second.
//   player  a list shaped as the player's, 31,416 records for 2,861
//           pipelines: one walk for every 64 pipelines built.
//   floor   6,000 pipelines that do not fit: the warm-up stops at the floor,
//           at most 64 pipelines and the other three threads' own under it, says
//           how many records it left, and has walked the heap once for every
//           64 it built; a pipeline a draw then asks for is built without
//           the heap being asked.
//   off     MW2_WARMUP_FLOOR_MB=0 with 10 MB free: every pipeline is built
//           and the heap is never asked.
//
// One list a process: the floor and the list's file are read once.
#include "gpu/vulkan/renderer_state.h"
#include "gpu/vulkan/warmup_floor.h"
#include "gpu/internal.h"
#include "gpu/draw_cuts.h"
#include "platform.h"
#include "report.h"
#include "switch/horizon.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace vk::renderer::detail;

namespace
{
    constexpr uint64_t kMB = 1ull << 20;
    constexpr uint32_t kBatch = vk::renderer::warmup_floor::kPipelines;
    // The scheduler and the three threads for the draws (CoreCount below),
    // which take the queue too while no world is drawn.
    constexpr uint32_t kThreads = 4;
    constexpr uint32_t kWalkMicroseconds = 100;
    constexpr uint64_t kVertex = 0x1111111111111111ull, kPixel = 0x2222222222222222ull;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        std::fprintf(stdout, "%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
        if (!ok) g_failures++;
    }

    // ---- the heap and the driver made here ----------------------------------
    std::atomic<int64_t> g_heapFree{ 0 }, g_heapLeast{ INT64_MAX };
    std::atomic<uint64_t> g_walks{ 0 }, g_links{ 0 }, g_shaders{ 0 };
    int64_t g_pipelineBytes = 0;

    void Set(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value) setenv(name, value, 1);
        else unsetenv(name);
#endif
    }

    // ---- the list -----------------------------------------------------------
    Recorded Record(uint32_t pipeline, uint32_t nth)
    {
        Recorded record;
        record.vertexShader = kVertex;
        record.pixelShader = kPixel;
        record.colourFormat = 44;     // VK_FORMAT_B8G8R8A8_UNORM
        record.depthFormat = 129;     // VK_FORMAT_D24_UNORM_S8_UINT
        record.topology = 3;          // a triangle list
        record.blendControl = pipeline;
        record.colourMask = 0xF;
        // What the key of a pipeline no longer holds and a record still does:
        // the records of one pipeline differ in these, as an older list's do.
        record.depthControl = nth;
        record.modeCntl = nth * 7;
        return record;
    }

    // The file as renderer_pipelines.cpp writes it: 'SMW2', version 5, the
    // shaders (hash, kind, words), the records.
    bool WriteList(const std::string& path, const std::vector<Recorded>& records)
    {
        std::FILE* file = std::fopen(path.c_str(), "wb");
        if (!file) return false;
        const uint32_t header[4] = { 0x32574D53, 5, 2, uint32_t(records.size()) };
        std::fwrite(header, sizeof header, 1, file);
        const uint32_t code[4] = { 1, 2, 3, 4 };
        for (const uint64_t hash : { kVertex, kPixel })
        {
            const uint32_t entry[2] = { uint32_t(hash == kPixel), 4 };
            std::fwrite(&hash, sizeof hash, 1, file);
            std::fwrite(entry, sizeof entry, 1, file);
            std::fwrite(code, sizeof code, 1, file);
        }
        std::fwrite(records.data(), sizeof(Recorded), records.size(), file);
        return std::fclose(file) == 0;
    }

    // `records` records for `pipelines` pipelines. As many of the one as of
    // the other: each record a pipeline of its own. Otherwise the first 15
    // records each a pipeline of its own, as a player's list begins; then
    // `early` of the new ones in the first tenth and the rest spread over the
    // list; every other record a pipeline named at least 64 records before
    // it, so no two of the warm-up's threads hold records of one unbuilt
    // pipeline. `last`: the list's last record is a pipeline of its own.
    std::vector<Recorded> List(uint32_t records, uint32_t pipelines, uint32_t early, bool last)
    {
        std::vector<Recorded> list;
        list.reserve(records);
        if (records == pipelines)
        {
            for (uint32_t at = 0; at < records; at++) list.push_back(Record(1 + at, 0));
            return list;
        }
        std::vector<uint32_t> firstAt(pipelines);
        const uint32_t tenth = records / 10;
        for (uint32_t i = 0; i < pipelines; i++)
        {
            if (i < 15) firstAt[i] = i;
            else if (i < 15 + early) firstAt[i] = 15 + uint64_t(i - 15) * (tenth - 15) / early;
            else firstAt[i] = tenth + uint64_t(i - 15 - early) * (records - tenth) / (pipelines - 15 - early);
        }
        if (last) firstAt[pipelines - 1] = records - 1;
        uint32_t next = 0;      // the pipelines named so far
        for (uint32_t at = 0; at < records; at++)
        {
            if (next < pipelines && firstAt[next] <= at)
            {
                list.push_back(Record(1 + next, 0));
                next++;
                continue;
            }
            // One of those named 64 records ago or more; before there are
            // such, one of the first 15, which the start builds itself.
            uint32_t settled = 0;
            while (settled < next && firstAt[settled] + 64 <= at) settled++;
            if (!settled) settled = 15;
            list.push_back(Record(1 + (at * 2654435761u) % settled, at));
        }
        return list;
    }

    // ---- the runtime's log, which says when the queue is through ------------
    std::string g_logPath;

    std::string Log()
    {
        std::ifstream file(g_logPath, std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }

    // The number before `after` in the log's first line that has it; -1 if no
    // line has it within `seconds`.
    long long WaitFor(const char* after, int seconds)
    {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        for (;;)
        {
            const std::string text = Log();
            const size_t at = text.find(after);
            if (at != std::string::npos)
            {
                size_t from = at;
                while (from > 0 && std::isdigit((unsigned char)text[from - 1])) from--;
                return from < at ? std::atoll(text.c_str() + from) : 0;
            }
            if (std::chrono::steady_clock::now() >= until) return -1;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    PipelineKey KeyOf(uint32_t pipeline)
    {
        PipelineKey key;
        key.vertexShader = kVertex;
        key.pixelShader = kPixel;
        key.colourFormat = 44;
        key.depthFormat = 129;
        key.topology = 3;
        key.blendControl = pipeline;
        key.colourMask = 0xF;
        return key;
    }
}

// ---- what renderer_pipelines.cpp asks of the rest of the renderer -----------
namespace vk::renderer::detail
{
    State g;

    // A shader compiled as a library of its stage, so a pipeline is a link.
    Shader BuildShader(shader::Type type, const uint32_t* code, size_t words)
    {
        Shader shader;
        shader.type = type;
        shader.code.assign(code, code + words);
        shader.library = VkPipeline(uintptr_t(0x100 + g_shaders.fetch_add(1)));
        return shader;
    }
    bool TakePrepared(uint64_t, Shader&) { return false; }
    bool DemandShader(shader::Type, uint64_t, const uint32_t*, size_t, Shader&, bool& queued) { return queued = false; }

    // The driver's link: a pipeline, and its piece of the heap gone.
    VkPipeline LinkPipeline(const PipelineKey&, const Shader&, const Shader&)
    {
        const uint64_t nth = g_links.fetch_add(1) + 1;
        const int64_t left = g_heapFree.fetch_sub(g_pipelineBytes) - g_pipelineBytes;
        int64_t least = g_heapLeast.load();
        while (left < least && !g_heapLeast.compare_exchange_weak(least, left)) {}
        return VkPipeline(uintptr_t(0x10000 + nth));
    }
    void TakeOptimisedPipelines() {}
    void PreparedHeld(uint64_t& handed, uint64_t& ready, uint64_t& released) { handed = ready = released = 0; }
    VkRenderPass GetRenderPass(VkFormat, VkFormat, VkSampleCountFlagBits) { return VK_NULL_HANDLE; }
}

namespace vk::pipeline
{
    bool LegacyMode() { return false; }
    bool OneCreation() { return false; }
    bool PipelineLibraries() { return true; }
    bool CacheKept() { return true; }
    void SaveCache() {}
    uint32_t CaptureFlags() { return 0; }
    void LogShaderStats(void*, uint64_t, uint64_t) {}
    void* Layout() { return nullptr; }
    int CreateGraphicsPipeline(const void*, void*, int*) { return VK_ERROR_UNKNOWN; }
}

namespace vk::shaders
{
    const VkDynamicState kDynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT };
    const uint32_t kDynamicStateCount = 1;
    VkPipelineRasterizationStateCreateInfo Rasterisation() { return {}; }
    const VkSpecializationInfo* NoAlphaTest() { return nullptr; }
}

// The draw cuts' switch (runtime/gpu/draw_cuts.cpp), which the pipelines'
// tables ask for their size: taken, as a player has them.
std::atomic<bool> gpu::cuts::g_on{ true };

void gpu::detail::SetCurrentDrawStage(const char*) {}
void report::Add(report::Cost, uint64_t) {}
void report::PipelineBuilt(int) {}
bool stutters::On() { return false; }
void stutters::Add(stutters::Cost, uint64_t) {}
void platform::SetThreadName(const char*) {}
void platform::SetThreadAffinity(platform::ThreadAffinityRole, uint32_t) {}
void platform::LowerThreadPriority() {}
// Four cores for the draws' threads: three of them, as on the console.
uint32_t platform::CoreCount(platform::ThreadAffinityRole) { return kThreads; }

// How much of the heap is free: counted, and as long in coming as a fiftieth
// of the real walk.
uint64_t horizon::HeapFree()
{
    g_walks.fetch_add(1);
    const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(kWalkMicroseconds);
    while (std::chrono::steady_clock::now() < until) {}
    return uint64_t(std::max<int64_t>(g_heapFree.load(), 0));
}

int main(int argc, char** argv)
{
    const std::string which = argc > 1 ? argv[1] : "";
    const bool there = which == "there", player = which == "player", floor = which == "floor", off = which == "off";
    if (!there && !player && !floor && !off)
    {
        std::fprintf(stdout, "which list: there, player, floor or off\n");
        return 2;
    }

    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / ("mw2_warmup_list_test_" + which);
    std::filesystem::remove_all(dir, ec);
    if (!std::filesystem::create_directories(dir, ec))
    {
        std::fprintf(stdout, "cannot make %s: %s\n", dir.string().c_str(), ec.message().c_str());
        return 2;
    }
    const std::string listPath = (dir / "shaders.bin").string();
    g_logPath = (dir / "log.txt").string();

    // The list, what the heap has and what a pipeline takes of it.
    constexpr uint64_t kFloor = 1024 * kMB;
    std::vector<Recorded> list;
    uint32_t pipelines = 0;
    if (there)
    {
        pipelines = 16;
        list = List(31000, pipelines, 0, true);
        g_heapFree = int64_t(1179 * kMB);
    }
    else if (player)
    {
        pipelines = 2861;
        list = List(31416, pipelines, 2247, false);
        g_heapFree = int64_t(1179 * kMB);
    }
    else if (floor)
    {
        pipelines = 6000;
        list = List(pipelines, pipelines, 0, false);
        g_heapFree = int64_t(kFloor + 48 * kMB);
    }
    else
    {
        pipelines = 3000;
        list = List(pipelines, pipelines, 0, false);
        g_heapFree = int64_t(10 * kMB);
    }
    g_pipelineBytes = 24 << 10;
    const int64_t heapAtStart = g_heapFree;
    std::vector<uint32_t> named;
    for (const Recorded& record : list) named.push_back(record.blendControl);
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    if (named.size() != pipelines || !WriteList(listPath, list))
    {
        std::fprintf(stdout, "the list names %zu pipelines for %u, or %s cannot be written\n", named.size(), pipelines,
                     listPath.c_str());
        return 2;
    }

    // The switches as the Switch has them (horizon::ApplyDefaults), and none
    // of the caller's.
    Set("MW2_SHADER_CACHE", listPath.c_str());
    Set("MW2_ASYNC_PIPELINES", "1");
    Set("MW2_WARMUP_FLOOR_MB", off ? "0" : nullptr);
    for (const char* name : { "MW2_SHADER_PREWARM_ALL", "MW2_COMPILE_THREADS", "MW2_PIPELINE_WAIT_MS", "MW2_LOG_ALL",
                              "MW2_LOG_TIME", "MW2_ASYNC_SHADERS", "MW2_TRACE_SHADER_LOADS" })
        Set(name, nullptr);

    // The runtime's lines to a file: its "ready" and "left unbuilt" lines are
    // how the warm-up says its queue is through.
    if (!std::freopen(g_logPath.c_str(), "w", stderr))
    {
        std::fprintf(stdout, "cannot write %s\n", g_logPath.c_str());
        return 2;
    }
    std::setvbuf(stderr, nullptr, _IONBF, 0);

    // No world is drawn at a start: the draws' threads take the queue too.
    SetCutsceneActive(true);
    const auto from = std::chrono::steady_clock::now();
    PrewarmFromCache();
    const uint32_t queued = GetWarmupStats().queued;
    const long long left = floor ? WaitFor(" recorded pipelines left unbuilt", 120) : 0;
    const long long ready = WaitFor(" recorded pipelines ready in", 120);
    const long long millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - from).count();
    const uint64_t walks = g_walks, links = g_links;
    const int64_t heapAfter = g_heapFree;

    std::fprintf(stdout, "%s: %zu records for %u pipelines, %u of the records queued; %llu pipelines built, the heap"
                         " asked %llu times; through in %lld ms\n",
                 which.c_str(), list.size(), pipelines, queued, (unsigned long long)links,
                 (unsigned long long)walks, millis);
    Check(queued == list.size() - 15, "the start builds the list's first 15 pipelines itself and queues the rest");
    Check(left >= 0 && ready >= 0, "the warm-up says when it is through with its queue");

    if (there)
    {
        Check(links == pipelines && ready == 1, "each of the 16 pipelines is built once, one of them by the queue");
        Check(walks <= 1, std::to_string(queued - 1) + " queued records whose pipelines are there ask the heap nothing: " +
                              std::to_string(walks) + " walk(s), for the one pipeline built");
        Check(millis < 1000, "the queue is through in under a second (" + std::to_string(millis) + " ms)");
    }
    if (player)
    {
        const uint64_t built = pipelines - 15;
        Check(links == pipelines && ready == (long long)built,
              "each of the 2,861 pipelines is built once, 2,846 of them by the queue");
        Check(walks <= (built + kBatch - 1) / kBatch + 2,
              "one walk of the heap for every 64 pipelines built: " + std::to_string(walks) + " for " +
                  std::to_string(built));
        Check(millis < 3000, "the queue is through in under three seconds (" + std::to_string(millis) + " ms)");
    }
    if (floor)
    {
        const int64_t each = g_pipelineBytes;
        const int64_t least = g_heapLeast;
        Check(heapAfter < int64_t(kFloor) && links < pipelines, "the warm-up stops once the heap is under the floor");
        // The one answer's 64, and what the three threads that did not ask
        // were building as the heap was read.
        Check(least >= int64_t(kFloor) - int64_t(kBatch + kThreads - 1) * each,
              "at most 64 pipelines and the other three threads' own under it: " +
                  std::to_string((int64_t(kFloor) - least + each - 1) / each) + " pipelines, " +
                  std::to_string((int64_t(kFloor) - least) >> 10) + " KB");
        Check(heapAtStart - heapAfter >= int64_t(48 * kMB), "and not before: it built down to the floor");
        Check(ready + left == (long long)queued,
              "every queued record is built or said to be left: " + std::to_string(ready) + " built, " +
                  std::to_string(left) + " left, " + std::to_string(queued) + " queued");
        Check(walks <= uint64_t(ready) / kBatch + 3,
              "one walk of the heap for every 64 pipelines built: " + std::to_string(walks) + " for " +
                  std::to_string(ready));

        // A pipeline a draw asks for, under the floor: built, and the heap
        // is not asked for it.
        const PipelineKey wanted = KeyOf(100000);
        VkPipeline built = VK_NULL_HANDLE;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!built && std::chrono::steady_clock::now() < until)
        {
            bool compiling = false;
            built = PipelineWhenReady(wanted, 0, 0, compiling);
            if (!built) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Check(built && g_links == links + 1 && g_walks == walks,
              "a pipeline a draw asks for under the floor is built, and the heap is not asked for it");
    }
    if (off)
    {
        Check(links == pipelines && ready == (long long)(pipelines - 15),
              "with no floor every pipeline is built, whatever is free");
        Check(walks == 0, "and the heap is never asked (" + std::to_string(walks) + " walks)");
    }

    StopWarmupScheduler();
    if (g_failures)
    {
        const std::string text = Log();
        std::fprintf(stdout, "---- the runtime's last lines ----\n%s\n",
                     text.substr(text.size() > 3000 ? text.size() - 3000 : 0).c_str());
    }
    std::fprintf(stdout, "warm-up list (%s): %d checks, %d failed\n", which.c_str(), g_checks, g_failures);
    return g_failures ? 1 : 0;
}
