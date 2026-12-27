#pragma once
// sdmc:/aw-nx/launchdata.bin: what the launcher leaves the game it starts
// (Exo Zombies is the multiplayer started with launch data that names its
// mode). The game takes the file and removes it at its start. Apart from
// main.cpp, so that tests/launcher_env_test.cpp can build it without libnx.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace launcher
{
    // Written as the launcher wrote it before: in place, the result not looked at.
    inline bool WriteLaunchData(const char* path, const std::vector<uint8_t>& data)
    {
        if (FILE* file = std::fopen(path, "wb"))
        {
            std::fwrite(data.data(), 1, data.size(), file);
            std::fclose(file);
        }
        return true;
    }

    inline std::string LaunchDataNotSaved(const char* path)
    {
        return std::string(path) + " could not be written (is the SD card full or write-protected?). "
               "The game was not started; free some space and try again.";
    }
}
