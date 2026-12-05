// What the player is in the middle of, as far as the runtime can tell: the
// sound's counters are kept by it (a boot's loading screen, a menu, a level's
// load with its film over it, play), and the sink's cushion follows it
// (audio_cushion.h). The runtime sees four things, and nothing else is read:
//
//  - a level began to load: the title asked for "<level>_load" (a fastfile
//    with the picture shown meanwhile, or the campaign's briefing film), which
//    every one of these games does for nothing else (kernel/files.cpp);
//  - a Bink film was opened or let go of (the same place: its file);
//  - a frame was presented, and whether it drew the world (the renderer's own
//    answer, the one the stutter detector and the report use);
//  - the film's name, for the one thing a name decides: a menu's background
//    (menus_bg) is the menu, and what plays before the first is the boot.
//
// So:
//   loading   a level is loading and no film but a menu's background is open;
//   cutscene  a level is loading with another film open (the campaign's briefing),
//             or a film other than a menu's background is open outside play;
//   play      the world was drawn in the last second and no level is loading;
//   boot      nothing yet: no menu background, no load, no world drawn;
//   menu      anything else: the menus, the start screen, a pause.
// A load ends with the world drawn again, six frames in a row and at least
// half a second after it began (the frames of the level being left are the
// world too).
//
// The tracker has no clock of its own and no thread of its own: its callers
// say when, in nanoseconds on any steady clock, and any thread may call. It is
// read once a mixer frame.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

namespace audio_phase
{
    enum class Phase : uint8_t { Boot, Menu, Loading, Cutscene, Play };
    constexpr uint32_t kPhases = 5;

    inline const char* Name(Phase phase)
    {
        switch (phase)
        {
        case Phase::Boot:     return "boot";
        case Phase::Menu:     return "menu";
        case Phase::Loading:  return "loading";
        case Phase::Cutscene: return "cutscene";
        case Phase::Play:     return "play";
        }
        return "?";
    }

    constexpr int64_t kWorldNs = 1'000'000'000;       // a world frame this recent is play
    constexpr int64_t kSettleNs = 500'000'000;        // a load's first half second is the level it left
    constexpr uint32_t kWorldStreak = 6;              // world frames in a row that end a load

    // Whether a film's file is a menu's background ("sp_menus_bg_main_menu.bik").
    inline bool MenuBackground(const char* name)
    {
        return name && std::strstr(name, "menus_bg") != nullptr;
    }

    class Tracker
    {
    public:
        void LevelLoading(int64_t nowNs)
        {
            m_loadSince.store(nowNs, std::memory_order_relaxed);
            m_streak.store(0, std::memory_order_relaxed);
            m_loaded.store(true, std::memory_order_relaxed);
            m_loading.store(true, std::memory_order_release);
        }

        void FilmOpened(const char* name)
        {
            const bool menu = MenuBackground(name);
            if (menu) m_menuSeen.store(true, std::memory_order_relaxed);
            else m_films.fetch_add(1, std::memory_order_relaxed);
            m_open.fetch_add(1, std::memory_order_relaxed);
            std::lock_guard<std::mutex> hold(m_lock);
            m_last = name ? name : "";
        }

        void FilmClosed(const char* name)
        {
            const bool menu = MenuBackground(name);
            if (!menu && m_films.load(std::memory_order_relaxed)) m_films.fetch_sub(1, std::memory_order_relaxed);
            if (m_open.load(std::memory_order_relaxed)) m_open.fetch_sub(1, std::memory_order_relaxed);
        }

        void WorldFrame(bool world, int64_t nowNs)
        {
            if (!world)
            {
                m_streak.store(0, std::memory_order_relaxed);
                return;
            }
            m_worldAt.store(nowNs, std::memory_order_relaxed);
            m_everWorld.store(true, std::memory_order_relaxed);
            const uint32_t streak = m_streak.fetch_add(1, std::memory_order_relaxed) + 1;
            if (m_loading.load(std::memory_order_acquire) && streak >= kWorldStreak &&
                nowNs - m_loadSince.load(std::memory_order_relaxed) >= kSettleNs)
                m_loading.store(false, std::memory_order_release);
        }

        Phase Now(int64_t nowNs) const
        {
            const bool film = m_films.load(std::memory_order_relaxed) != 0;   // a menu's background is silent: no cutscene
            if (m_loading.load(std::memory_order_acquire)) return film ? Phase::Cutscene : Phase::Loading;
            if (m_everWorld.load(std::memory_order_relaxed) &&
                nowNs - m_worldAt.load(std::memory_order_relaxed) < kWorldNs)
                return Phase::Play;
            if (!m_menuSeen.load(std::memory_order_relaxed) && !m_everWorld.load(std::memory_order_relaxed) &&
                !m_loaded.load(std::memory_order_relaxed))
                return Phase::Boot;
            if (m_films.load(std::memory_order_relaxed)) return Phase::Cutscene;
            return Phase::Menu;
        }

        // The film opened last, for the log: its file's name.
        std::string LastFilm() const
        {
            std::lock_guard<std::mutex> hold(m_lock);
            return m_last;
        }

        uint32_t FilmsOpen() const { return m_open.load(std::memory_order_relaxed); }

    private:
        std::atomic<bool> m_loading{ false }, m_loaded{ false }, m_menuSeen{ false }, m_everWorld{ false };
        std::atomic<int64_t> m_loadSince{ 0 }, m_worldAt{ 0 };
        std::atomic<uint32_t> m_streak{ 0 }, m_open{ 0 }, m_films{ 0 };
        mutable std::mutex m_lock;
        std::string m_last;
    };

    // The runtime's one tracker (audio_phase.cpp), on the steady clock.
    void LevelLoading();
    void FilmOpened(const char* file);
    void FilmClosed(const char* file);
    void WorldFrame(bool world);
    Phase Now();
    std::string LastFilm();
}
