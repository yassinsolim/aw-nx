#pragma once
// The files a title's achievements are kept in, in the game folder's
// achievements/: the rexglue runtime's two (fnxf_xiii's), which PortZone lists
// a port's achievements from, and which the Android app's Achievements screen
// reads (docs/achievements.md).
//
//   <TitleID>.toml  what this player has earned: an [unlocked.<id>] table for
//                   each, with filetime = when, a Windows FILETIME (100 ns
//                   steps since 1601, UTC)
//   names.toml      every achievement of the title, from its SPA at each start:
//                   title_id = "<TitleID>", then an [[achievements]] table for
//                   each with id, gamerscore, flags, icon, and label_<language>,
//                   description_<language> and locked_<language> in each
//                   language the title has texts in (xdbf::LanguageName)
//   <id>.png        its picture, as the SPA has it
//
// Nothing here knows the guest, so tests/achievement_store_test.cpp builds it
// on its own.
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace achievements
{
    // Now as a Windows FILETIME.
    uint64_t FileTimeNow();

    // An unlock file's text as id -> when. Both of rexglue's forms are read:
    // [unlocked.<id>] tables with filetime, and the older unlocked = [<id>, ...],
    // whose times are not known (0). What is not one of them is passed over.
    std::map<uint32_t, uint64_t> ParseUnlocks(std::string_view text);
    // The unlock file for these, by id.
    std::string FormatUnlocks(const std::map<uint32_t, uint64_t>& unlocked);

    // A TOML basic string, quotes included: the escapes TOML has, and U+FFFD
    // for what is not UTF-8 (a parser refuses the whole file for one byte of it).
    std::string TomlString(std::string_view text);

    // One achievement as names.toml has it.
    struct Named
    {
        uint32_t id = 0, gamerscore = 0, flags = 0;
        std::string icon;   // its picture's file beside names.toml, "" for none
        struct Texts
        {
            std::string language;   // xdbf::LanguageName
            std::string label, description, locked;
        };
        std::vector<Texts> texts;
    };
    std::string FormatNames(uint32_t titleId, const std::vector<Named>& all);

    // What has been earned, kept in an unlock file: each change written whole
    // before Add returns (kernel::WriteFileAtomically), so a run killed the
    // moment after keeps it.
    class Store
    {
    public:
        // Reads `file`, or the copy the last write kept beside it (.bak) when
        // the file itself is not there: an earlier run lost between the two
        // renames of a write.
        void Open(const std::filesystem::path& file);

        enum class Added
        {
            kNew,        // earned now, and written
            kAlready,    // earned before
            kNotSaved,   // earned now, but the file could not be written
        };
        Added Add(uint32_t id, uint64_t filetime);

        bool Has(uint32_t id) const;
        std::map<uint32_t, uint64_t> All() const;
        const std::filesystem::path& File() const { return file_; }

    private:
        mutable std::mutex lock_;
        std::filesystem::path file_;
        std::map<uint32_t, uint64_t> unlocked_;
    };
}
