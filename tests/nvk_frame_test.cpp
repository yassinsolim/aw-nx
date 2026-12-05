// What the driver switches do at each frame's end (NvkSwitchFrame,
// runtime/gpu/vulkan/renderer_nvk_switch.cpp), compiled here as the Switch
// compiles it, with a Mesa of three structures and the rest of the renderer
// as stand-ins.
//
// The fault this is here for (5 Dec 2026, measured on a console): the hook's
// ten-second line was a function named Report at file scope, called without a
// qualifier from inside vk::renderer::detail, where the name finds
// vk::renderer::Report first -- the whole report of a run's end. With
// MW2_REPORT=1, which every measuring run has, that report was written once a
// frame: 8,044 of them in one launch, 2.3 ms of the renderer's thread a frame
// and stalls of a third of a second. Nothing failed to compile or to link.
//
// So: the hook is called for thousands of frames with the report on, a turn
// running, and the driver's counters moving. The run's report must never be
// asked for, and the log may gain one `nvk: last 10 s` line for each ten
// seconds that pass and nothing else. The check waits out one such interval
// (ten seconds of the clock) to see the line come, once.
#include "gpu/vulkan/renderer_state.h"
#include "gpu/vulkan/renderer_nvk_switch.h"
#include "gpu/vulkan/recorder.h"
#include "report.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace vk::renderer::detail;

// ---- Mesa's side: the three structures, at the version the renderer knows ----
extern "C" {
vk::nvk_switch::StateCopy vk_bo2_copy_state = { 1 };
vk::nvk_switch::Copies nvk_bo2_copies = { 1 };
vk::nvk_switch::KindViews nvk_bo2_kind_views = { 1 };
}

namespace
{
    int g_failures = 0;
    int g_checks = 0;
    std::atomic<uint64_t> g_runReports{ 0 };
    std::atomic<uint64_t> g_labels{ 0 };

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stdout, "FAIL: %s\n", what.c_str());
    }

    std::vector<std::string> Lines(const std::string& path)
    {
        std::ifstream in(path);
        std::vector<std::string> lines;
        for (std::string line; std::getline(in, line);)
            if (!line.empty()) lines.push_back(line);
        return lines;
    }

    size_t Count(const std::vector<std::string>& lines, const char* text)
    {
        size_t found = 0;
        for (const std::string& line : lines) found += line.find(text) != std::string::npos;
        return found;
    }

    void Set(const char* name, const char* value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value : "");
#else
        if (value) setenv(name, value, 1);
        else unsetenv(name);
#endif
    }
}

// ---- what renderer_nvk_switch.cpp asks of the rest of the runtime -----------
// The report of a run's end. The frame's hook has no business with it.
void vk::renderer::Report() { g_runReports.fetch_add(1); }
void report::Variant(const char*) { g_labels.fetch_add(1); }
// The recorder, not threaded: a call queued for it runs where it is queued.
bool vk::record::detail::threaded = false;
VkCommandBuffer vk::record::detail::into = VK_NULL_HANDLE;
void (*vk::record::detail::settle)() = nullptr;
void (*vk::record::detail::release)() = nullptr;
void* vk::record::detail::Reserve(uint32_t) { return nullptr; }
void vk::record::detail::Publish(bool) {}

int main()
{
    // The report on, as a measuring run has it, and one switch in turn every
    // fifty world frames, so that the turn's part of the hook runs too.
    Set("MW2_REPORT", "1");
    Set("MW2_NVK_COPY_ENGINE_TURN", "50");
    for (const char* name : { "MW2_NVK_STATE_COPY", "MW2_NVK_STATE_COPY_TURN", "MW2_NVK_COPY_ENGINE", "MW2_NVK_KIND_VIEWS",
                              "MW2_NVK_KIND_VIEWS_TURN", "MW2_LOG_TIME" })
        Set(name, nullptr);

    // The runtime's lines to a file, as warmup_list_test.cpp takes them.
    const std::string log = (std::filesystem::temp_directory_path() / "nvk-frame-test.log").string();
    if (!std::freopen(log.c_str(), "w", stderr))
    {
        std::fprintf(stdout, "cannot write %s\n", log.c_str());
        return 2;
    }
    std::setvbuf(stderr, nullptr, _IONBF, 0);

    const auto from = std::chrono::steady_clock::now();
    const auto intervals = [&] {
        return size_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - from).count() / 10);
    };

    NvkSwitchStart();
    Check(Count(Lines(log), "nvk: driver paths:") == 1, "the start says the three paths in one line");
    Check(nvk_bo2_copies.engine == vk::nvk_switch::kImageCopies, "a turn starts with the path on");

    // A frame: the driver counts some binds and copies, then the hook.
    const auto frames = [](int count) {
        for (int i = 0; i < count; i++)
        {
            vk_bo2_copy_state.copies += 300;
            vk_bo2_copy_state.bits_skipped += 2000;
            nvk_bo2_copies.copies_engine += nvk_bo2_copies.engine ? 3 : 0;
            nvk_bo2_copies.copies_meta += nvk_bo2_copies.engine ? 0 : 3;
            NvkSwitchFrame(true);
        }
    };

    constexpr int kFrames = 20000;
    frames(kFrames);
    std::vector<std::string> lines = Lines(log);
    Check(g_runReports.load() == 0, "the report of a run's end is not asked for by a frame (" +
                                        std::to_string(g_runReports.load()) + " times in " + std::to_string(kFrames) + " frames)");
    Check(Count(lines, "nvk: last 10 s") <= intervals(),
          "no more than one ten-second line for each ten seconds (" + std::to_string(Count(lines, "nvk: last 10 s")) + " after " +
              std::to_string(kFrames) + " frames)");
    Check(lines.size() == 1 + Count(lines, "nvk: last 10 s"),
          "the frames write nothing else (" + std::to_string(lines.size()) + " lines in the log)");
    Check(g_labels.load() == 2 * (kFrames / 50), "the turn's label is written at each period's first frame and at each "
                                                 "change, " + std::to_string(g_labels.load()) + " times");
    Check(nvk_bo2_copies.engine == 0 || nvk_bo2_copies.engine == vk::nvk_switch::kImageCopies,
          "the turn leaves the path on or off");

    // One interval later the line comes, once, and it is the switches' own.
    std::this_thread::sleep_until(from + std::chrono::milliseconds(10200));
    frames(1000);
    lines = Lines(log);
    const size_t said = Count(lines, "nvk: last 10 s");
    Check(said >= 1 && said <= intervals(), "the ten-second line once the ten seconds are over (" + std::to_string(said) + ")");
    Check(Count(lines, "image copies:") == said && Count(lines, "kind views:") == said, "it is the three paths' line");
    Check(lines.size() == 1 + said, "and nothing else (" + std::to_string(lines.size()) + " lines in the log)");
    Check(g_runReports.load() == 0, "still no report of a run's end (" + std::to_string(g_runReports.load()) + ")");

    std::fprintf(stdout, "nvk-frame: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
