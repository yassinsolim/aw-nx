// The runtime's one phase tracker (audio_phase.h), on the steady clock.
#include "audio_phase.h"

#include <chrono>

namespace
{
    audio_phase::Tracker g_tracker;

    int64_t SteadyNanoseconds()
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}

void audio_phase::LevelLoading() { g_tracker.LevelLoading(SteadyNanoseconds()); }
void audio_phase::FilmOpened(const char* file) { g_tracker.FilmOpened(file); }
void audio_phase::FilmClosed(const char* file) { g_tracker.FilmClosed(file); }
void audio_phase::WorldFrame(bool world) { g_tracker.WorldFrame(world, SteadyNanoseconds()); }
audio_phase::Phase audio_phase::Now() { return g_tracker.Now(SteadyNanoseconds()); }
std::string audio_phase::LastFilm() { return g_tracker.LastFilm(); }
