#pragma once
// What the player has put in sdmc:/aw-nx: the disc's executables, the map
// packs, the Compatibility Packs and the title update, as the Android app's
// start screen and Add DLC tell them (Dlc.kt).
#include <string>
#include <vector>

namespace content
{
    struct MapPack
    {
        int number = 0;         // dlc<n>.id at the package's root
        std::string name;       // the package's English display name
    };

    struct Found
    {
        bool campaign = false;          // game/default.xex
        bool multiplayer = false;       // game/default_mp.xex
        size_t packages = 0;            // Advanced Warfare's, anywhere under dlc/
        std::vector<MapPack> mapPacks;  // by number
        bool compatibility[7] = {};     // [n]: Compatibility Pack n (1 to 6)
        std::string titleUpdate;        // the update's file name; empty without one
        std::string titleUpdatePath;    // and where it is

        int MissingCompatibilityPacks() const;
        // The updated multiplayer (awmp17) plays: the update and all six
        // Compatibility Packs. With one missing the title stops at its menu.
        bool UpdateReady() const { return !titleUpdate.empty() && MissingCompatibilityPacks() == 0; }
        // What it lacks, for the player: "title update 17, Compatibility Pack
        // 6"; empty when it is ready.
        std::string Missing() const;
    };

    // Reads the game folder and every package under the dlc folder: their
    // headers and file tables, a few kilobytes each.
    Found Scan(const char* gameFolder, const char* dlcFolder);
    // A file at the root of a package (the title update's default_mp.xexp)
    // written to `outPath`: "" once it is there, else what went wrong.
    std::string ExtractFile(const std::string& packagePath, const char* name, const std::string& outPath);
}
