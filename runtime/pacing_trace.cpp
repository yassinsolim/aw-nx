// See pacing_trace.h.
#include "pacing_trace.h"
#include "crash.h"
#include "diagnostics.h"
#include "log.h"
#include "guest.h"

#include "platform.h"
#ifndef _WIN32
#include <dirent.h>
#endif

#include <cstring>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace
{
    struct Entry { int64_t at; uint32_t value; uint32_t thread; char event; };
    // 24 bytes an entry: 384 MB on a PC or a phone, which is more than the
    // Switch's heap has to spare in a level, so 24 MB there, some ten seconds
    // of a match (MW2_TRACE_PACING_FROM says which).
#ifdef MW2_SWITCH
    constexpr size_t kEntries = 1u << 20;
#else
    constexpr size_t kEntries = 16u << 20;
#endif

    // The threads that noted something, by the name they were registered
    // under and the title's own for them: the file's "# <id> <name>" lines,
    // on every system (Linux lists its tasks' names as well).
    std::mutex g_namesLock;
    std::map<uint32_t, std::string> g_names;

    void Register()
    {
        thread_local bool registered = false;
        if (registered) return;
        registered = true;
        const char* name = crash::CurrentThreadName();
        std::lock_guard g(g_namesLock);
        std::string& mine = g_names[platform::ThreadId()];
        if (mine.empty()) mine = name ? name : "a thread nobody registered";
    }
    std::vector<Entry> g_entries;
    std::atomic<size_t> g_next{ 0 };
    const std::chrono::steady_clock::time_point g_began = std::chrono::steady_clock::now();

    const char* Path()
    {
        static const char* path = diag::Text("MW2_TRACE_PACING");
        return path;
    }

    // MW2_TRACE_PACING_FROM=<seconds>: nothing is noted before then. A level
    // whose slow part is minutes in fills the table on the way there.
    int64_t From()
    {
        static const int64_t from = int64_t(diag::Number("MW2_TRACE_PACING_FROM")) * 1'000'000;
        return from;
    }
}

int64_t pacing::Microseconds()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now() - g_began).count();
}

#if MW2_DIAGNOSTICS
bool pacing::On() { return Path() != nullptr; }

void pacing::Note(Event event, uint32_t value)
{
    if (!On()) return;
    static const bool sized = (g_entries.resize(kEntries), true);
    (void)sized;
    Register();
    const int64_t now = Microseconds();
    if (now < From()) return;
    const size_t at = g_next.fetch_add(1, std::memory_order_relaxed);
    if (at >= kEntries) return;
    g_entries[at] = { now, value, platform::ThreadId(), char(event) };
}

void pacing::Write()
{
    if (!On()) return;
    FILE* f = std::fopen(Path(), "w");
    if (!f) return;
    // The threads by name, for the thread column.
#ifndef _WIN32
    if (DIR* tasks = opendir("/proc/self/task"))
    {
        while (dirent* task = readdir(tasks))
        {
            if (task->d_name[0] == '.') continue;
            char path[64], name[32] = "";
            std::snprintf(path, sizeof path, "/proc/self/task/%s/comm", task->d_name);
            if (FILE* comm = std::fopen(path, "r"))
            {
                if (std::fgets(name, sizeof name, comm)) name[std::strcspn(name, "\n")] = 0;
                std::fclose(comm);
            }
            std::fprintf(f, "# %s %s\n", task->d_name, name);
        }
        closedir(tasks);
    }
#endif
    {
        std::lock_guard g(g_namesLock);
        for (const auto& [thread, name] : g_names) std::fprintf(f, "# %u %s\n", thread, name.c_str());
    }
    const size_t count = std::min(g_next.load(), kEntries);
    for (size_t i = 0; i < count; i++)
        std::fprintf(f, "%lld %c %u %u\n", (long long)g_entries[i].at, g_entries[i].event,
                     g_entries[i].value, g_entries[i].thread);
    std::fclose(f);
    LOGI("pacing: %zu events written to %s", count, Path());
}

void pacing::Named(const char* name)
{
    if (!On() || !name || !name[0]) return;
    const char* registered = crash::CurrentThreadName();
    std::lock_guard g(g_namesLock);
    g_names[platform::ThreadId()] = std::string(name) + (registered ? std::string(", ") + registered : std::string());
}

void pacing::NoteCallers(uint32_t r1)
{
    if (!On()) return;
    // Each frame's back chain is at 0(r1); a function saves its return
    // address at -8 from its caller's stack pointer.
    uint32_t frame = r1;
    for (int level = 0; level < 3 && frame; level++)
    {
        const uint32_t caller = uint32_t(*GuestPtr<be32>(frame));
        if (!caller) break;
        Note(kCaller, uint32_t(*GuestPtr<be32>(caller - 8)));
        frame = caller;
    }
}
#endif
