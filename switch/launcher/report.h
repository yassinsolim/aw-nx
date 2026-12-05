#pragma once
// What a bug report needs from the console, in sdmc:/aw-nx/report.txt: the
// versions, how the launcher was started, what is on the SD card, the
// settings without the relay password, and the ends of the logs.
#include "content.h"

#include <cstdint>
#include <string>
#include <vector>

// The title id of the HOME tile's forwarder (switch/TILE_ID, from the build; 0 on the Switch 2, which has none).
#ifndef AW_NX_TILE_ID
#define AW_NX_TILE_ID 0
#endif

namespace report
{
    inline constexpr uint64_t kTileId = AW_NX_TILE_ID;

    struct Console
    {
        std::string firmware;       // "18.1.0"
        std::string atmosphere;     // "1.8.0", empty without it
        std::string model;          // "OLED"
        bool application = false;   // started as a game (the Homebrew Menu opened by holding R, or the tile), not from the album
        bool tile = false;          // started from this project's HOME tile: this process's program id is kTileId
        bool forwarder = false;     // from any HOME tile: that one, or the one sphaira makes for this NRO
        uint64_t memory = 0;        // bytes this process may use
        uint64_t heap = 0;          // bytes of that the loader left for the program (the override heap)
    };

    Console Read();

    // Writes sdmc:/aw-nx/report.txt; "" once written, else what went wrong.
    std::string Write(const Console& console, const content::Found& found, const std::vector<std::string>& env);
}
