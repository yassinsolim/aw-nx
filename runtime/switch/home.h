#pragma once
// Where the game's files are on the SD card, for the launcher and the game
// alike (both include this, and both decide the same way).
//
// The Switch's is sdmc:/aw-nx; the Switch 2's is sdmc:/aw-nx2, so the two
// builds never share settings, caches or programs. Either may also be kept in
// the launcher's own folder under sdmc:/switch (sdmc:/switch/aw-nx2 beside
// aw-nx2.nro): that one is used when the game's files are there and not in
// the folder at the root. The root's is the default, for a card with neither.
#include <map>
#include <mutex>
#include <string>
#include <sys/stat.h>

namespace home
{
#if defined(__SWITCH2__)
    inline constexpr const char* kRoot = "sdmc:/aw-nx2";
    inline constexpr const char* kInSwitch = "sdmc:/switch/aw-nx2";
#else
    inline constexpr const char* kRoot = "sdmc:/aw-nx";
    inline constexpr const char* kInSwitch = "sdmc:/switch/aw-nx";
#endif
    // How texts name the folder; Text() puts the one in use in its place.
    inline constexpr const char* kWritten = "sdmc:/aw-nx";

    inline bool Exists(const std::string& path)
    {
        struct stat st;
        return stat(path.c_str(), &st) == 0;
    }

    inline bool HasGame(const std::string& folder)
    {
        return Exists(folder + "/game/default.xex") || Exists(folder + "/game/default_mp.xex");
    }

    // Decided once, at the first call (after the SD card is mounted).
    inline const std::string& Folder()
    {
        static const std::string folder = !HasGame(kRoot) && HasGame(kInSwitch) ? kInSwitch : kRoot;
        return folder;
    }

    // A path kept for the life of the program, as a C string.
    inline const char* Kept(const std::string& path)
    {
        static std::mutex lock;
        static std::map<std::string, std::string> paths;
        std::lock_guard<std::mutex> hold(lock);
        return paths.try_emplace(path, path).first->second.c_str();
    }

    // A path in the folder ("" for the folder itself).
    inline const char* At(const char* relative)
    {
        return Kept(*relative ? Folder() + "/" + relative : Folder());
    }

    // One of the game's programs (aw.nro, awmp.nro, awmp17.nro): in the
    // folder's bin; failing that, in the other folder's (the game's files at
    // the root and its programs beside the launcher, or the reverse). Where
    // neither has it, the first, for the message that names it. The launcher
    // starts them and a program that is asked for another looks for it with
    // this, so both look in the same places.
    inline const char* ProgramPath(const std::string& name)
    {
        const std::string relative = "bin/" + name;
        const char* path = At(relative.c_str());
        if (Exists(path)) return path;
        const char* otherFolder = Folder() == kRoot ? kInSwitch : kRoot;
        const std::string elsewhere = std::string(otherFolder) + "/" + relative;
        return Exists(elsewhere) ? Kept(elsewhere) : path;
    }

    inline bool HasProgram(const std::string& name) { return Exists(ProgramPath(name)); }

    // A text that names sdmc:/aw-nx, with the folder in use in its place.
    inline std::string Text(std::string text)
    {
        const std::string& folder = Folder();
        const size_t length = std::char_traits<char>::length(kWritten);
        for (size_t at = text.find(kWritten); at != std::string::npos; at = text.find(kWritten, at))
        {
            const char next = at + length < text.size() ? text[at + length] : '\0';
            const bool whole = !(next == '-' || next == '_' || (next >= '0' && next <= '9') ||
                                 (next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z'));
            if (whole)
            {
                text.replace(at, length, folder);
                at += folder.size();
            }
            else
                at += length;
        }
        return text;
    }
}
