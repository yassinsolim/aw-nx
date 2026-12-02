#pragma once
// A title's achievements, kept on this machine: there is no Xbox LIVE to keep
// them (docs/achievements.md).
//
// The title says it has earned one by XUserWriteAchievements, which reaches
// XAM as the XGI app's message 0x000B0008 (kernel/xam.cpp), never as an import
// of its own. Each is recorded once, with when, in the game folder's
// achievements/<TitleID>.toml (achievement_store.h), written whole before the
// title hears back; and shown: a popup over the game (toast.h).
//
// At each start the title's achievements, their texts in every language it
// has and their pictures are written beside it (names.toml, <id>.png) from its
// own executable's SPA, so PortZone can list them without running the game.
#include <cstdint>
#include <filesystem>

namespace achievements
{
    // With the title's image loaded and the kernel started (kernel::Spa).
    // `gameRoot` holds the achievements/ folder: the game folder, and on the
    // Switch, where the disc's files are in its game/, the port's folder
    // (sdmc:/aw-nx).
    void Start(const std::filesystem::path& gameRoot);

    // The title says the player at controller `user` has earned `id`.
    void Earned(uint32_t user, uint32_t id);

    // The console line `achievement <id>` (MW2_CONSOLE, docs/switches.md): console.cpp
    // sends the message the title sends for it (XUserWriteAchievements) to XAM, to
    // try the files and the popup without playing to one. True for such a line,
    // which never reaches the title, with the id it names (0 when it names none).
    bool ConsoleLine(const char* line, uint32_t& id);
}
