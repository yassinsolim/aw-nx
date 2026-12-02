// The title's SPA (xdbf.h).
#include "xdbf.h"

#include <cstring>

namespace
{
    uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
    uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    uint64_t Be64(const uint8_t* p) { return uint64_t(Be32(p)) << 32 | Be32(p + 4); }

    constexpr uint64_t FourCc(const char (&text)[5])
    {
        return uint64_t(uint8_t(text[0])) << 24 | uint64_t(uint8_t(text[1])) << 16 |
               uint64_t(uint8_t(text[2])) << 8 | uint64_t(uint8_t(text[3]));
    }

    constexpr size_t kHeader = 24, kEntry = 18, kFree = 8;
    // A table's head: its four letters, version, size and the count of what follows.
    constexpr size_t kTableHead = 14;
    constexpr size_t kAchievement = 0x24;

    // The section's four letters and the count after them, where it is whole.
    bool Table(xdbf::Bytes bytes, const char (&magic)[5], uint32_t& count)
    {
        if (!bytes.data || bytes.size < kTableHead || std::memcmp(bytes.data, magic, 4) != 0) return false;
        count = Be16(bytes.data + 12);
        return true;
    }
}

const char* xdbf::LanguageName(uint32_t language)
{
    static const char* const kNames[] = { "english", "japanese", "german", "french", "spanish", "italian",
                                          "korean", "tchinese", "portuguese", "schinese", "polish", "russian" };
    return language >= kEnglish && language <= kLastLanguage ? kNames[language - 1] : nullptr;
}

xdbf::Database::Database(const uint8_t* data, size_t size) : data_(data), size_(size)
{
    if (!data || size < kHeader || std::memcmp(data, "XDBF", 4) != 0) return;
    const uint64_t entries = Be32(data + 8), used = Be32(data + 12), free = Be32(data + 16);
    const uint64_t base = kHeader + entries * kEntry + free * kFree;
    if (used > entries || base > size) return;
    used_ = uint32_t(used);
    base_ = size_t(base);
    valid_ = true;
}

xdbf::Bytes xdbf::Database::Entry(uint16_t section, uint64_t id) const
{
    if (!valid_) return {};
    for (uint32_t i = 0; i < used_; i++)
    {
        const uint8_t* entry = data_ + kHeader + size_t(i) * kEntry;
        if (Be16(entry) != section || Be64(entry + 2) != id) continue;
        const uint64_t at = uint64_t(base_) + Be32(entry + 10), length = Be32(entry + 14);
        if (at + length > size_) return {};
        return { data_ + at, size_t(length) };
    }
    return {};
}

std::vector<xdbf::Achievement> xdbf::Database::Achievements() const
{
    std::vector<Achievement> all;
    const Bytes table = Entry(kMetadata, FourCc("XACH"));
    uint32_t count = 0;
    if (!Table(table, "XACH", count)) return all;
    for (uint32_t i = 0; i < count && kTableHead + (size_t(i) + 1) * kAchievement <= table.size; i++)
    {
        const uint8_t* p = table.data + kTableHead + size_t(i) * kAchievement;
        Achievement a;
        a.id = Be16(p);
        a.label = Be16(p + 2);
        a.description = Be16(p + 4);
        a.unachieved = Be16(p + 6);
        a.image = Be32(p + 8);
        a.gamerscore = Be16(p + 12);
        a.flags = Be32(p + 16);
        all.push_back(a);
    }
    return all;
}

std::map<uint16_t, std::string> xdbf::Database::Strings(uint32_t language) const
{
    std::map<uint16_t, std::string> strings;
    const Bytes table = Entry(kStrings, language);
    uint32_t count = 0;
    if (!Table(table, "XSTR", count)) return strings;
    size_t at = kTableHead;
    for (uint32_t i = 0; i < count && at + 4 <= table.size; i++)
    {
        const uint16_t id = Be16(table.data + at), length = Be16(table.data + at + 2);
        at += 4;
        if (at + length > table.size) break;
        strings[id].assign(reinterpret_cast<const char*>(table.data + at), length);
        at += length;
    }
    return strings;
}

std::vector<uint32_t> xdbf::Database::Languages() const
{
    std::vector<uint32_t> languages;
    for (uint32_t language = kEnglish; language <= kLastLanguage; language++)
    {
        uint32_t count = 0;
        if (Table(Entry(kStrings, language), "XSTR", count)) languages.push_back(language);
    }
    return languages;
}

uint32_t xdbf::Database::DefaultLanguage() const
{
    const Bytes xstc = Entry(kMetadata, FourCc("XSTC"));
    if (!xstc.data || xstc.size < 16 || std::memcmp(xstc.data, "XSTC", 4) != 0) return kEnglish;
    const uint32_t language = Be32(xstc.data + 12);
    return LanguageName(language) ? language : kEnglish;
}
