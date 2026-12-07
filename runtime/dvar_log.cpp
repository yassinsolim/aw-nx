// MW2_DVAR_LOG's side of the runtime (dvar_log.h has what it does and when).
#include "dvar_log.h"
#include "env.h"
#include "log.h"

#include <chrono>

namespace
{
    dvar_log::Log* Make()
    {
#if defined(AW_TITLE)
        const char* const names = env::Text("MW2_DVAR_LOG");
        if (!names) return nullptr;
        static dvar_log::Log log(names);
        if (!log.Names()) return nullptr;
        LOGI("dvar: MW2_DVAR_LOG names %zu: each said %u s after a level runs, %u presents after a console line, and alone when its value is not the one last said",
             log.Names(), unsigned(dvar_log::kSettleMs / 1000), unsigned(dvar_log::kConsoleFrames));
        return &log;
#else
        return nullptr;   // the register hook is Advanced Warfare's (graphics_preset.cpp)
#endif
    }

    dvar_log::Log* Instance()
    {
        static dvar_log::Log* const log = Make();
        return log;
    }
}

void dvar_log::Registered(uint32_t name, uint32_t dvar)
{
    if (Log* const log = Instance(); log && name) log->Note(GuestPtr<const char>(name), dvar);
}

void dvar_log::ConsoleRan()
{
    if (Log* const log = Instance()) log->ConsoleRan();
}

void dvar_log::Present()
{
    Log* const log = Instance();
    if (!log) return;
    const uint64_t milliseconds = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    log->Present(milliseconds, [](const char* line) { LOGI("%s", line); });
}
