// What achievements are made of (runtime/achievements.h), short of the title:
//
//   * the SPA's reader (runtime/xdbf.h), on an XDBF made here, with an XACH
//     table, an XSTC, English and German string tables and two pictures, and
//     on damaged ones, which must give what is whole and never read past the
//     bytes;
//   * the XEX header's resource table (runtime/kernel/xex_header.h), where
//     the SPA is found by the title ID;
//   * the unlock file (runtime/achievement_store.h): an achievement is
//     recorded once, it is on disk before Add returns, it is read back by the
//     next run, both of rexglue's forms are read, and the copy a write keeps
//     is read when the file itself was lost;
//   * names.toml's text, TOML's escapes and what is not UTF-8;
//   * the popup's queue and fade (runtime/toast.h).
//
// No game file: everything is made here, under a temporary directory.
#include "achievement_store.h"
#include "toast.h"
#include "xdbf.h"
#include "kernel/xex_header.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    void Be16(std::vector<uint8_t>& out, uint32_t v) { out.push_back(uint8_t(v >> 8)); out.push_back(uint8_t(v)); }
    void Be32(std::vector<uint8_t>& out, uint32_t v)
    {
        for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(v >> shift));
    }
    void Be64(std::vector<uint8_t>& out, uint64_t v) { Be32(out, uint32_t(v >> 32)); Be32(out, uint32_t(v)); }
    void Bytes(std::vector<uint8_t>& out, const std::string& text) { out.insert(out.end(), text.begin(), text.end()); }

    std::string ReadText(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // An XDBF as the console's SPA is laid out: a header, the entry table
    // (with room for more than are used), the free table, then the data.
    struct Section
    {
        uint16_t kind;
        uint64_t id;
        std::vector<uint8_t> data;
    };
    std::vector<uint8_t> MakeXdbf(const std::vector<Section>& sections, uint32_t room = 8, uint32_t freeRoom = 2)
    {
        std::vector<uint8_t> out;
        Bytes(out, "XDBF");
        Be32(out, 0x10000);
        Be32(out, room);
        Be32(out, uint32_t(sections.size()));
        Be32(out, freeRoom);
        Be32(out, 0);
        uint32_t offset = 0;
        for (const Section& s : sections)
        {
            Be16(out, s.kind);
            Be64(out, s.id);
            Be32(out, offset);
            Be32(out, uint32_t(s.data.size()));
            offset += uint32_t(s.data.size());
        }
        out.resize(24 + size_t(room) * 18 + size_t(freeRoom) * 8, 0);
        for (const Section& s : sections) out.insert(out.end(), s.data.begin(), s.data.end());
        return out;
    }

    std::vector<uint8_t> Table(const char* magic, uint16_t count, const std::vector<uint8_t>& body)
    {
        std::vector<uint8_t> out;
        Bytes(out, magic);
        Be32(out, 1);
        Be32(out, uint32_t(14 + body.size()));
        Be16(out, count);
        out.insert(out.end(), body.begin(), body.end());
        return out;
    }

    std::vector<uint8_t> Xach()
    {
        std::vector<uint8_t> body;
        // id, label, description, unachieved, image, gamerscore, unknown, flags, four unknowns
        const uint32_t rows[][7] = {
            { 1, 10, 11, 12, 100, 10, 0x00000008 | 3 },   // listed before it is earned
            { 2, 20, 21, 22, 101, 25, 0x00000003 },       // secret
            { 3, 30, 31, 32, 999, 0, 0x00000008 },        // no picture, no gamerscore
        };
        for (const auto& r : rows)
        {
            Be16(body, r[0]); Be16(body, r[1]); Be16(body, r[2]); Be16(body, r[3]);
            Be32(body, r[4]); Be16(body, r[5]); Be16(body, 0); Be32(body, r[6]);
            for (int i = 0; i < 4; i++) Be32(body, 0);
        }
        return Table("XACH", 3, body);
    }

    std::vector<uint8_t> Xstr(const std::vector<std::pair<uint16_t, std::string>>& strings)
    {
        std::vector<uint8_t> body;
        for (const auto& [id, text] : strings)
        {
            Be16(body, id);
            Be16(body, uint32_t(text.size()));
            Bytes(body, text);
        }
        return Table("XSTR", uint16_t(strings.size()), body);
    }

    std::vector<uint8_t> Spa()
    {
        std::vector<uint8_t> xstc;
        Bytes(xstc, "XSTC");
        Be32(xstc, 1);
        Be32(xstc, 4);
        Be32(xstc, 1);
        return MakeXdbf({
            { 1, 0x58414348, Xach() },
            { 1, 0x58535443, xstc },
            { 3, 1, Xstr({ { 10, "First Blood" }, { 11, "Win a match." }, { 12, "Win one." },
                           { 20, "Hidden" }, { 21, "Found it." }, { 22, "" },
                           { 30, "Quote \"\\ and\ttab" }, { 31, "Line\nbreak" }, { 32, "x" } }) },
            { 3, 3, Xstr({ { 10, "Erstes Blut" }, { 11, "Gewinne ein Match." }, { 12, "Gewinne eins." },
                           { 20, "Versteckt" }, { 30, "\xC3\x9C" "ber" } }) },
            { 2, 100, { 0x89, 'P', 'N', 'G', 1, 2, 3 } },
            { 2, 101, { 0x89, 'P', 'N', 'G', 4, 5, 6, 7 } },
        });
    }

    void TestXdbf()
    {
        const std::vector<uint8_t> spa = Spa();
        const xdbf::Database db(spa.data(), spa.size());
        Check(db.Valid(), "a whole XDBF is valid");
        const std::vector<xdbf::Achievement> all = db.Achievements();
        Check(all.size() == 3, "three achievements");
        if (all.size() == 3)
        {
            Check(all[0].id == 1 && all[0].label == 10 && all[0].description == 11 && all[0].unachieved == 12,
                  "the first's id and string ids");
            Check(all[0].image == 100 && all[0].gamerscore == 10, "the first's picture and gamerscore");
            Check((all[0].flags & xdbf::kShowUnachieved) != 0, "the first is listed before it is earned");
            Check((all[1].flags & xdbf::kShowUnachieved) == 0 && all[1].gamerscore == 25, "the second is secret, 25G");
            Check(all[2].gamerscore == 0 && all[2].image == 999, "the third");
        }
        const std::vector<uint32_t> languages = db.Languages();
        Check(languages == std::vector<uint32_t>({ 1, 3 }), "English and German tables");
        Check(db.DefaultLanguage() == 1, "the XSTC's language");
        const auto english = db.Strings(1), german = db.Strings(3);
        Check(english.size() == 9 && english.at(10) == "First Blood" && english.at(22).empty(), "English strings");
        Check(german.at(30) == "\xC3\x9C" "ber" && german.count(21) == 0, "German strings, one missing");
        Check(db.Strings(5).empty(), "no Spanish table");
        const xdbf::Bytes picture = db.Entry(xdbf::kImage, 101);
        Check(picture.size == 8 && picture.data && picture.data[4] == 4, "a picture by its id");
        Check(!db.Entry(xdbf::kImage, 999).data, "a missing picture");
        Check(std::string(xdbf::LanguageName(1)) == "english" && std::string(xdbf::LanguageName(12)) == "russian" &&
                  !xdbf::LanguageName(0) && !xdbf::LanguageName(13),
              "language names");

        // Damaged: every length cut short is read without reaching past it.
        for (size_t size = 0; size < spa.size(); size++)
        {
            const std::vector<uint8_t> cut(spa.begin(), spa.begin() + size);
            const xdbf::Database d(cut.data(), cut.size());
            const auto list = d.Achievements();
            (void)d.Strings(1);
            (void)d.Languages();
            (void)d.DefaultLanguage();
            Check(list.size() <= 3, "a cut file has no more than the whole");
        }
        std::vector<uint8_t> wrong = spa;
        wrong[0] = 'Y';
        Check(!xdbf::Database(wrong.data(), wrong.size()).Valid(), "another magic is not an XDBF");
        Check(!xdbf::Database(nullptr, 0).Valid(), "nothing is not an XDBF");
        // A table claiming more rows than it holds gives the whole ones.
        std::vector<uint8_t> xach = Xach();
        xach[13] = 200;
        const std::vector<uint8_t> claims = MakeXdbf({ { 1, 0x58414348, xach } });
        Check(xdbf::Database(claims.data(), claims.size()).Achievements().size() == 3, "an overlong count");
        // An entry past the end is no entry.
        std::vector<uint8_t> past = MakeXdbf({ { 2, 7, { 1, 2, 3, 4 } } });
        past.resize(past.size() - 2);
        Check(!xdbf::Database(past.data(), past.size()).Entry(xdbf::kImage, 7).data, "an entry past the end");
        // No XACH, no achievements.
        const std::vector<uint8_t> none = MakeXdbf({ { 3, 1, Xstr({ { 1, "a" } }) } });
        Check(xdbf::Database(none.data(), none.size()).Achievements().empty(), "no XACH");
    }

    void TestResource()
    {
        std::vector<uint8_t> header;
        Bytes(header, "XEX2");
        Be32(header, 0);
        Be32(header, 0x1000);
        Be32(header, 0);
        Be32(header, 0);
        Be32(header, 2);          // optional headers
        Be32(header, 0x00010001); // another key first
        Be32(header, 0x12345678);
        Be32(header, 0x000002FF);
        Be32(header, 40);         // the resource table, at 40
        Be32(header, 4 + 2 * 16);
        Bytes(header, "FFFE07D1");
        Be32(header, 0x83000000);
        Be32(header, 10);
        Bytes(header, "415608cb");
        Be32(header, 0x83DA0000);
        Be32(header, 644933);
        uint32_t address = 0, size = 0;
        Check(kernel::xex::FindResource(header.data(), header.size(), "415608CB", address, size) &&
                  address == 0x83DA0000 && size == 644933,
              "the SPA by the title ID, either case");
        Check(!kernel::xex::FindResource(header.data(), header.size(), "41560817", address, size), "another title ID");
        Check(!kernel::xex::FindResource(header.data(), 30, "415608CB", address, size), "a header cut short");
        Check(!kernel::xex::FindResource(nullptr, 0, "415608CB", address, size), "no header");
    }

    void TestUnlocks(const fs::path& folder)
    {
        using achievements::Store;
        const fs::path file = folder / "41560914.toml";
        Store store;
        store.Open(file);
        Check(store.All().empty(), "a first run has earned none");
        Check(store.Add(12, 133000000000000000ull) == Store::Added::kNew, "the first unlock is new");
        // On disk before Add returned: a kill now keeps it.
        const auto onDisk = achievements::ParseUnlocks(ReadText(file));
        Check(onDisk.size() == 1 && onDisk.at(12) == 133000000000000000ull, "written before Add returns");
        Check(store.Add(12, 133000000000000001ull) == Store::Added::kAlready, "the same one again is not new");
        Check(store.Add(3, 133000000000000002ull) == Store::Added::kNew, "another is new");
        Check(!fs::exists(fs::path(file.string() + ".tmp")), "no temporary is left");

        Store next;
        next.Open(file);
        const auto all = next.All();
        Check(all.size() == 2 && all.at(12) == 133000000000000000ull && all.at(3) == 133000000000000002ull,
              "the next run reads both, with their first times");
        Check(next.Has(3) && !next.Has(4), "Has");

        // The file lost between the renames of a write: its copy is read.
        fs::remove(file);
        Store lost;
        lost.Open(file);
        Check(lost.Has(12), "the .bak is read when the file is not there");

        const std::string text = achievements::FormatUnlocks({ { 1, 5 }, { 70000, 133500000000000000ull } });
        Check(text.find("[unlocked.70000]\nfiletime = 133500000000000000\n") != std::string::npos, "rexglue's form");
        Check(achievements::ParseUnlocks(text).size() == 2, "it reads back");
        const auto older = achievements::ParseUnlocks("# older\nunlocked = [ 4, 9,\n 12 ]\n[other]\nfiletime = 3\n");
        Check(older.size() == 3 && older.at(9) == 0, "the older array form, times unknown");
        const auto spaced = achievements::ParseUnlocks(
            "[ unlocked.\"7\" ]\r\nfiletime=42 # a comment\r\n[unlocked.0]\nfiletime = 1\n[unlocked.x]\n[[unlocked]]\n");
        Check(spaced.size() == 1 && spaced.at(7) == 42, "spacing, quotes, CRLF, comments; 0 and words are no ids");
        Check(achievements::ParseUnlocks("[unlocked.5]\n").at(5) == 0, "a table without a time");
        const uint64_t now = achievements::FileTimeNow();
        Check(now > 133000000000000000ull && now < 140000000000000000ull, "now as a FILETIME (2022 to 2044)");
    }

    void TestNames()
    {
        Check(achievements::TomlString("a\"b\\c\nd\te\x01") == "\"a\\\"b\\\\c\\nd\\te\\u0001\"", "TOML escapes");
        Check(achievements::TomlString("\xC3\x9C\xE2\x80\xA6") == "\"\xC3\x9C\xE2\x80\xA6\"", "UTF-8 passes");
        Check(achievements::TomlString("a\xFF" "b\xC3") == "\"a\xEF\xBF\xBD" "b\xEF\xBF\xBD\"", "not UTF-8 is U+FFFD");
        Check(achievements::TomlString("\xED\xA0\x80") == "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\"", "a surrogate is not UTF-8");

        achievements::Named a;
        a.id = 1;
        a.gamerscore = 10;
        a.flags = 11;
        a.icon = "1.png";
        a.texts.push_back({ "english", "First \"Blood\"", "Win.", "Win one." });
        a.texts.push_back({ "german", "Erstes Blut", "", "" });
        const std::string names = achievements::FormatNames(0x41560914, { a });
        Check(names.find("title_id = \"41560914\"\n") != std::string::npos, "title_id, eight hex digits");
        Check(names.find("\n[[achievements]]\nid = 1\ngamerscore = 10\nflags = 11\nicon = \"1.png\"\n") !=
                  std::string::npos,
              "an entry's numbers and picture");
        Check(names.find("label_english = \"First \\\"Blood\\\"\"\n") != std::string::npos, "an escaped label");
        Check(names.find("locked_german = \"\"\n") != std::string::npos, "an empty text is kept");
        Check(achievements::FormatNames(0x415608CB, {}).find("achievements = []\n") != std::string::npos,
              "a title with none says so");
    }

    toast::Picture Picture(uint32_t width)
    {
        toast::Picture p;
        p.width = width;
        p.height = 2;
        p.pixels.assign(size_t(width) * 2 * 4, 0xFF);
        return p;
    }

    void TestToast()
    {
        using namespace std::chrono;
        const auto t0 = steady_clock::now();
        Check(!toast::Now(t0).picture, "nothing is up at first");
        toast::Show(toast::Picture{});
        Check(!toast::Now(t0).picture, "an empty picture is dropped");
        toast::Show(Picture(4));
        toast::Show(Picture(6));
        const toast::Shown first = toast::Now(t0);
        Check(first.picture && first.picture->width == 4 && first.opacity == 0.0f, "the first, fading in");
        const toast::Shown held = toast::Now(t0 + toast::kFadeIn + milliseconds(10));
        Check(held.serial == first.serial && held.opacity == 1.0f, "held, the same popup");
        const toast::Shown fading = toast::Now(t0 + toast::kFadeIn + toast::kHold + toast::kFadeOut / 2);
        Check(fading.opacity > 0.4f && fading.opacity < 0.6f, "half faded out");
        const auto after = t0 + toast::kFadeIn + toast::kHold + toast::kFadeOut;
        const toast::Shown second = toast::Now(after);
        Check(second.picture && second.picture->width == 6 && second.serial == first.serial + 1, "then the second");
        Check(!toast::Now(after + toast::kFadeIn + toast::kHold + toast::kFadeOut).picture, "then none");
        Check(toast::HeightFor(1080) == 90 && toast::HeightFor(0) == 90 && toast::HeightFor(200) == 48 &&
                  toast::HeightFor(4320) == 180,
              "a twelfth of the picture, 48 to 180");
    }
}

int main()
{
    const fs::path folder = fs::temp_directory_path() / "mw2-achievements-test";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder);

    TestXdbf();
    TestResource();
    TestUnlocks(folder);
    TestNames();
    TestToast();

    fs::remove_all(folder, ec);
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
