// Only in the Switch program a profile is recorded with (AW_NX_PGO=generate,
// tools/switch_pgo.py). The counters begin at zero MW2_PGO_AFTER seconds after
// the renderer starts (default 150), so that the loads before play are not in
// them, and go to sdmc:/aw-nx/pgo MW2_PGO_FOR seconds later (default 120), once:
// a run ended from the HOME menu has them on the card already.
#include "training.h"
#include "../log.h"

#include <chrono>
#include <cstdlib>
#include <thread>

extern "C"
{
    void __gcov_reset(void);
    void __gcov_dump(void);
}

void pgo::StartTraining()
{
    const auto seconds = [](const char* name, int otherwise) {
        const char* value = std::getenv(name);
        return std::chrono::seconds(value && *value ? std::atoi(value) : otherwise);
    };
    std::thread([after = seconds("MW2_PGO_AFTER", 150), lasts = seconds("MW2_PGO_FOR", 120)] {
        std::this_thread::sleep_for(after);
        __gcov_reset();
        LOGI("pgo: counting from here");
        std::this_thread::sleep_for(lasts);
        __gcov_dump();
        LOGI("pgo: the counts are in sdmc:/aw-nx/pgo");
    }).detach();
}
