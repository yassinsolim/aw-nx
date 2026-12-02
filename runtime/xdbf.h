#pragma once
// The title's SPA: an XDBF ("Xbox database file") the executable carries as the
// resource named by its title ID (kernel::Spa). It is what the console's
// dashboard knew of the title: its achievements (the XACH table), their
// pictures (PNG files in the image section, by number), every text of both in
// each language the title was made in (an XSTR table per language), and the
// XLAST the presence lines come from (XSRC, presence.cpp).
// https://free60.org/System-Software/Formats/XDBF/
//
// Read-only and bounds-checked: everything handed back points into the bytes
// it was given, and nothing in a damaged file reaches past them. Free of the
// guest and the runtime, so tests/xdbf_test.cpp builds it on its own.
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace xdbf
{
    // The three kinds of entry.
    enum Section : uint16_t
    {
        kMetadata = 1,   // XACH, XSTC, XSRC, ... by their four letters
        kImage = 2,      // PNG files, by number
        kStrings = 3,    // an XSTR table, by language
    };

    // XC_LANGUAGE_*: the console's numbers for the languages a table is in,
    // 1 English to 12 Russian.
    constexpr uint32_t kEnglish = 1, kLastLanguage = 12;
    // "english", "japanese", "german", "french", "spanish", "italian",
    // "korean", "tchinese", "portuguese", "schinese", "polish", "russian":
    // the names the rexglue runtime's names.toml keys its texts by
    // (achievement_store.h). Null for a number that is none of them.
    const char* LanguageName(uint32_t language);

    // XACHIEVEMENT_DETAILS_SHOWUNACHIEVED: listed before it is earned. An
    // achievement without it is a secret one.
    constexpr uint32_t kShowUnachieved = 0x8;

    // One achievement, as the XACH table has it.
    struct Achievement
    {
        uint16_t id = 0;
        uint16_t label = 0, description = 0, unachieved = 0;   // its texts, by string id
        uint32_t image = 0;                                     // its picture, in the image section
        uint16_t gamerscore = 0;
        uint32_t flags = 0;
    };

    struct Bytes
    {
        const uint8_t* data = nullptr;
        size_t size = 0;
    };

    class Database
    {
    public:
        Database(const uint8_t* data, size_t size);
        bool Valid() const { return valid_; }

        // An entry's bytes, or none.
        Bytes Entry(uint16_t section, uint64_t id) const;
        // The XACH table, in its order; empty where there is none.
        std::vector<Achievement> Achievements() const;
        // A language's table, string id -> UTF-8 text; empty where the title
        // has none in that language.
        std::map<uint16_t, std::string> Strings(uint32_t language) const;
        // The languages it has a table in, ascending.
        std::vector<uint32_t> Languages() const;
        // The language its XSTC names as its own, or English.
        uint32_t DefaultLanguage() const;

    private:
        const uint8_t* data_ = nullptr;
        size_t size_ = 0;
        uint32_t used_ = 0;   // entries in the table
        size_t base_ = 0;     // where the entries' offsets count from
        bool valid_ = false;
    };
}
