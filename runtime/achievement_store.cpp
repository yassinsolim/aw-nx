// The files a title's achievements are kept in (achievement_store.h).
#include "achievement_store.h"
#include "kernel/durable.h"
#include "log.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

namespace fs = std::filesystem;

namespace
{
    bool Space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

    std::string_view Trim(std::string_view text)
    {
        while (!text.empty() && Space(text.front())) text.remove_prefix(1);
        while (!text.empty() && Space(text.back())) text.remove_suffix(1);
        return text;
    }

    // A whole decimal number of digits alone.
    bool Number(std::string_view text, uint64_t& value)
    {
        if (text.empty() || text.size() > 20) return false;
        value = 0;
        for (const char c : text)
        {
            if (c < '0' || c > '9') return false;
            const uint64_t next = value * 10 + uint64_t(c - '0');
            if (next / 10 != value) return false;   // past 64 bits
            value = next;
        }
        return true;
    }

    // A key's value with a comment after it left off.
    std::string_view Value(std::string_view text)
    {
        const size_t hash = text.find('#');
        return Trim(hash == std::string_view::npos ? text : text.substr(0, hash));
    }

    bool Read(const fs::path& path, std::string& text)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return !in.bad();
    }

    // The next code point of UTF-8 text at `at`, moving past it; false for a
    // sequence that is not UTF-8 (a stray continuation byte, one cut short, an
    // overlong form, a surrogate, past U+10FFFF), which moves one byte.
    bool NextUtf8(std::string_view text, size_t& at)
    {
        const uint8_t c = uint8_t(text[at]);
        size_t length = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        if (!length || at + length > text.size()) { at++; return false; }
        uint32_t cp = length == 1 ? c : length == 2 ? (c & 0x1F) : length == 3 ? (c & 0x0F) : (c & 0x07);
        for (size_t i = 1; i < length; i++)
        {
            const uint8_t next = uint8_t(text[at + i]);
            if ((next & 0xC0) != 0x80) { at++; return false; }
            cp = cp << 6 | (next & 0x3F);
        }
        static const uint32_t kLeast[] = { 0, 0, 0x80, 0x800, 0x10000 };
        if (cp < kLeast[length] || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) { at++; return false; }
        at += length;
        return true;
    }
}

uint64_t achievements::FileTimeNow()
{
    // 1601 to 1970 in 100 ns steps; the system clock counts from 1970.
    constexpr uint64_t kFrom1601 = 116444736000000000ull;
    const auto since1970 = std::chrono::duration_cast<std::chrono::duration<int64_t, std::ratio<1, 10000000>>>(
        std::chrono::system_clock::now().time_since_epoch());
    return kFrom1601 + uint64_t(since1970.count());
}

std::map<uint32_t, uint64_t> achievements::ParseUnlocks(std::string_view text)
{
    std::map<uint32_t, uint64_t> unlocked;
    bool topLevel = true;    // before the first table
    uint32_t table = 0;      // the [unlocked.<id>] these lines are in, or 0
    for (size_t at = 0; at < text.size();)
    {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = Trim(text.substr(at, end - at));
        const size_t lineStart = at;
        at = end + 1;
        if (line.empty() || line[0] == '#') continue;

        if (line[0] == '[')
        {
            topLevel = false;
            table = 0;
            const size_t close = line.find(']');
            if (line.size() < 2 || line[1] == '[' || close == std::string_view::npos) continue;
            std::string_view name = Trim(line.substr(1, close - 1));
            if (name.substr(0, 8) != "unlocked") continue;
            name = Trim(name.substr(8));
            if (name.empty() || name[0] != '.') continue;
            name = Trim(name.substr(1));
            if (name.size() >= 2 && (name.front() == '"' || name.front() == '\'') && name.back() == name.front())
                name = name.substr(1, name.size() - 2);
            uint64_t id = 0;
            if (!Number(name, id) || id == 0 || id > UINT32_MAX) continue;
            table = uint32_t(id);
            unlocked.emplace(table, 0);   // its time once the table says it
            continue;
        }

        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        const std::string_view key = Trim(line.substr(0, equals));
        if (table && key == "filetime")
        {
            uint64_t filetime = 0;
            if (Number(Value(line.substr(equals + 1)), filetime)) unlocked[table] = filetime;
        }
        else if (topLevel && key == "unlocked")
        {
            // The older form, an array of ids, on as many lines as it takes.
            const size_t open = text.find('[', lineStart + equals);
            const size_t close = open == std::string_view::npos ? open : text.find(']', open);
            if (close == std::string_view::npos) break;
            std::string_view list = text.substr(open + 1, close - open - 1);
            while (!list.empty())
            {
                const size_t comma = list.find(',');
                uint64_t id = 0;
                if (Number(Trim(list.substr(0, comma)), id) && id && id <= UINT32_MAX) unlocked.emplace(uint32_t(id), 0);
                if (comma == std::string_view::npos) break;
                list.remove_prefix(comma + 1);
            }
            const size_t after = text.find('\n', close);
            at = after == std::string_view::npos ? text.size() : after + 1;
        }
    }
    return unlocked;
}

std::string achievements::FormatUnlocks(const std::map<uint32_t, uint64_t>& unlocked)
{
    std::string text =
        "# The achievements earned in this game, written as each is earned (docs/achievements.md):\n"
        "# [unlocked.<id>] and filetime, when, as a Windows FILETIME (100 ns steps since 1601, UTC).\n";
    char entry[96];
    for (const auto& [id, filetime] : unlocked)
    {
        std::snprintf(entry, sizeof entry, "\n[unlocked.%u]\nfiletime = %llu\n", id, (unsigned long long)filetime);
        text += entry;
    }
    return text;
}

std::string achievements::TomlString(std::string_view text)
{
    std::string out = "\"";
    for (size_t at = 0; at < text.size();)
    {
        const uint8_t c = uint8_t(text[at]);
        if (c >= 0x80)
        {
            const size_t from = at;
            if (NextUtf8(text, at)) out.append(text.substr(from, at - from));
            else out += "\xEF\xBF\xBD";
            continue;
        }
        at++;
        switch (c)
        {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\t': out += "\\t"; break;
        case '\n': out += "\\n"; break;
        case '\f': out += "\\f"; break;
        case '\r': out += "\\r"; break;
        default:
            if (c < 0x20 || c == 0x7F)
            {
                char escape[8];
                std::snprintf(escape, sizeof escape, "\\u%04X", c);
                out += escape;
            }
            else out += char(c);
        }
    }
    return out + "\"";
}

std::string achievements::FormatNames(uint32_t titleId, const std::vector<Named>& all)
{
    std::ostringstream out;
    char title[16];
    std::snprintf(title, sizeof title, "%08X", titleId);
    out << "# The game's achievements, from its own disc (its executable's SPA), written by the game at\n"
           "# each start (docs/achievements.md). Their pictures are the <id>.png beside this.\n\n"
        << "title_id = \"" << title << "\"\n";
    if (all.empty()) out << "achievements = []\n";
    for (const Named& a : all)
    {
        out << "\n[[achievements]]\nid = " << a.id << "\ngamerscore = " << a.gamerscore << "\nflags = " << a.flags << "\n";
        if (!a.icon.empty()) out << "icon = " << TomlString(a.icon) << "\n";
        for (const Named::Texts& t : a.texts)
        {
            out << "label_" << t.language << " = " << TomlString(t.label) << "\n";
            out << "description_" << t.language << " = " << TomlString(t.description) << "\n";
            out << "locked_" << t.language << " = " << TomlString(t.locked) << "\n";
        }
    }
    return out.str();
}

void achievements::Store::Open(const fs::path& file)
{
    std::lock_guard guard(lock_);
    file_ = file;
    unlocked_.clear();
    std::string text;
    if (Read(file, text))
    {
        unlocked_ = ParseUnlocks(text);
        return;
    }
    fs::path backup = file;
    backup += ".bak";
    if (Read(backup, text))
    {
        unlocked_ = ParseUnlocks(text);
        LOGW("achievement: %s was not there; %zu earned read from %s", file.string().c_str(), unlocked_.size(),
             backup.string().c_str());
    }
}

achievements::Store::Added achievements::Store::Add(uint32_t id, uint64_t filetime)
{
    std::lock_guard guard(lock_);
    if (!unlocked_.emplace(id, filetime).second) return Added::kAlready;
    const std::string text = FormatUnlocks(unlocked_);
    if (file_.empty() || !kernel::WriteFileAtomically(file_, text.data(), text.size()))
    {
        LOGE("achievement: %u could not be written to %s; it counts for this run only", id, file_.string().c_str());
        return Added::kNotSaved;
    }
    return Added::kNew;
}

bool achievements::Store::Has(uint32_t id) const
{
    std::lock_guard guard(lock_);
    return unlocked_.count(id) != 0;
}

std::map<uint32_t, uint64_t> achievements::Store::All() const
{
    std::lock_guard guard(lock_);
    return unlocked_;
}
