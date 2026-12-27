#pragma once
// sdmc:/aw-nx/launchdata.bin: what the launcher leaves the game it starts
// (Exo Zombies is the multiplayer started with launch data that names its
// mode). The game takes the file and removes it at its start. Apart from
// main.cpp, so that tests/launcher_env_test.cpp can build it without libnx.
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace launcher
{
    // Whole or not at all: a card that cannot take all of it (full, or the
    // power gone part-way) used to leave an empty or short file, which the
    // game takes for the launch data it was given and so started the plain
    // multiplayer when the player had chosen Exo Zombies, with no word of it.
    // Written to "<path>.tmp" first and moved into place only when whole; a
    // rename does not replace a file on the Switch, so the old one goes first.
    inline bool WriteLaunchData(const char* path, const std::vector<uint8_t>& data)
    {
        const std::string temporary = std::string(path) + ".tmp";
        FILE* file = std::fopen(temporary.c_str(), "wb");
        if (!file) return false;
        bool ok = std::fwrite(data.data(), 1, data.size(), file) == data.size();
        ok = std::fflush(file) == 0 && ok;
        ok = fsync(fileno(file)) == 0 && ok;
        ok = std::fclose(file) == 0 && ok;
        if (ok)
        {
            std::remove(path);
            ok = std::rename(temporary.c_str(), path) == 0;
        }
        if (!ok) std::remove(temporary.c_str());
        return ok;
    }

    inline std::string LaunchDataNotSaved(const char* path)
    {
        return std::string(path) + " could not be written (is the SD card full or write-protected?). "
               "The game was not started; free some space and try again.";
    }
}
