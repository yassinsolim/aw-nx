// A title's achievements (achievements.h).
#include "achievements.h"
#include "achievement_store.h"
#include "toast.h"
#include "xdbf.h"
#include "kernel/kernel.h"
#include "log.h"
#include "title.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    struct Known
    {
        uint32_t gamerscore = 0;
        uint32_t image = 0;
        std::string name;   // in the run's language, else English
    };

    std::mutex g_lock;
    std::map<uint32_t, Known> g_known;   // the title's, by id; empty where its executable lists none
    uint32_t g_language = xdbf::kEnglish;
    achievements::Store g_store;

    // "Achievement unlocked" in the console's languages (XC_LANGUAGE_*), for
    // the popup the desktop draws in the run's language.
    const char* Header(uint32_t language)
    {
        static const char* const kHeaders[] = {
            "Achievement unlocked",
            "\xE5\xAE\x9F\xE7\xB8\xBE\xE3\x81\xAE\xE3\x83\xAD\xE3\x83\x83\xE3\x82\xAF\xE3\x81\x8C\xE8\xA7\xA3\xE9\x99"
            "\xA4\xE3\x81\x95\xE3\x82\x8C\xE3\x81\xBE\xE3\x81\x97\xE3\x81\x9F",
            "Erfolg freigeschaltet",
            "Succ\xC3\xA8s d\xC3\xA9verrouill\xC3\xA9",
            "Logro desbloqueado",
            "Obiettivo sbloccato",
            "\xEB\x8F\x84\xEC\xA0\x84 \xEA\xB3\xBC\xEC\xA0\x9C \xEC\x9E\xA0\xEA\xB8\x88 \xED\x95\xB4\xEC\xA0\x9C",
            "\xE6\x88\x90\xE5\xB0\xB1\xE5\xB7\xB2\xE8\xA7\xA3\xE9\x8E\x96",
            "Conquista desbloqueada",
            "\xE6\x88\x90\xE5\xB0\xB1\xE5\xB7\xB2\xE8\xA7\xA3\xE9\x94\x81",
            "Osi\xC4\x85gni\xC4\x99" "cie odblokowane",
            "\xD0\x94\xD0\xBE\xD1\x81\xD1\x82\xD0\xB8\xD0\xB6\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5 \xD1\x80\xD0\xB0\xD0\xB7"
            "\xD0\xB1\xD0\xBB\xD0\xBE\xD0\xBA\xD0\xB8\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB0\xD0\xBD\xD0\xBE",
        };
        return language >= xdbf::kEnglish && language <= xdbf::kLastLanguage ? kHeaders[language - 1] : kHeaders[0];
    }

    std::string TitleIdText()
    {
        char text[16];
        std::snprintf(text, sizeof text, "%08X", unsigned(T_TITLE_ID));
        return text;
    }

    // Whether the file holds exactly these bytes.
    bool Holds(const fs::path& path, const std::string& bytes)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        const std::string there((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return there == bytes;
    }

    // names.toml and the pictures, each written only where it differs from
    // what is there: once, then again only for another executable.
    void WriteNames(const fs::path& folder, const std::string& names, const std::map<std::string, std::string>& pictures)
    {
        size_t written = 0;
        for (const auto& [file, bytes] : pictures)
            if (!Holds(folder / file, bytes))
            {
                if (!kernel::WriteFileAtomically(folder / file, bytes.data(), bytes.size())) return;
                written++;
            }
        const bool changed = !Holds(folder / "names.toml", names);
        if (changed && !kernel::WriteFileAtomically(folder / "names.toml", names.data(), names.size())) return;
        LOGI("achievement: %s %s, %zu of %zu pictures written", (folder / "names.toml").string().c_str(),
             changed ? "written" : "as it was", written, pictures.size());
    }

    // The popup: composed here with the console's own fonts (toast_compose.cpp)
    // and laid over the game's picture by the presenter (toast.h).
    void Announce(uint32_t id, const Known& known)
    {
        uint32_t size = 0;
        const xdbf::Database spa(kernel::Spa(size), size);
        const xdbf::Bytes png = spa.Entry(xdbf::kImage, known.image);
        const std::vector<uint8_t> picture(png.data, png.data + png.size);
        const std::string line =
            known.gamerscore ? std::to_string(known.gamerscore) + "G - " + known.name : known.name;
        uint32_t language;
        {
            std::lock_guard guard(g_lock);
            language = g_language;
        }
        toast::Picture popup = toast::Compose(Header(language), line, picture, toast::HeightFor(toast::WindowHeight()));
        if (!popup.width) LOGI("achievement: %u is not shown: this build draws no popup", id);
        toast::Show(std::move(popup));
    }
}

void achievements::Start(const fs::path& gameRoot)
{
    const fs::path folder = gameRoot / "achievements";
    const std::string titleId = TitleIdText();
    g_store.Open(folder / (titleId + ".toml"));
    const std::map<uint32_t, uint64_t> earned = g_store.All();

    uint32_t size = 0;
    const uint8_t* data = kernel::Spa(size);
    const xdbf::Database spa(data, size);
    const std::vector<xdbf::Achievement> list = spa.Achievements();
    if (list.empty())
    {
        LOGI("achievement: the executable lists no achievements%s; %zu earned are kept in %s",
             data ? "" : " (it has no SPA)", earned.size(), g_store.File().string().c_str());
        return;
    }

    // Every text in every language the title has; the run's own is the
    // console's where the title has it, else English, else the title's own.
    const std::vector<uint32_t> languages = spa.Languages();
    std::map<uint32_t, std::map<uint16_t, std::string>> strings;
    for (const uint32_t language : languages) strings[language] = spa.Strings(language);
    const uint32_t console = kernel::ConsoleLanguage();
    const uint32_t language = strings.count(console) ? console
                            : strings.count(xdbf::kEnglish) ? xdbf::kEnglish
                                                             : spa.DefaultLanguage();
    auto text = [&](uint32_t in, uint16_t id) {
        const auto table = strings.find(in);
        if (table == strings.end()) return std::string();
        const auto found = table->second.find(id);
        return found == table->second.end() ? std::string() : found->second;
    };

    std::vector<Named> named;
    std::map<std::string, std::string> pictures;
    uint32_t total = 0, earnedScore = 0;
    {
        std::lock_guard guard(g_lock);
        g_language = language;
        for (const xdbf::Achievement& a : list)
        {
            Known& known = g_known[a.id];
            known.gamerscore = a.gamerscore;
            known.image = a.image;
            known.name = text(language, a.label);
            if (known.name.empty()) known.name = text(xdbf::kEnglish, a.label);
            total += a.gamerscore;
            if (earned.count(a.id)) earnedScore += a.gamerscore;

            Named entry;
            entry.id = a.id;
            entry.gamerscore = a.gamerscore;
            entry.flags = a.flags;
            if (const xdbf::Bytes png = spa.Entry(xdbf::kImage, a.image); png.size)
            {
                entry.icon = std::to_string(a.id) + ".png";
                pictures[entry.icon].assign(reinterpret_cast<const char*>(png.data), png.size);
            }
            for (const uint32_t in : languages)
                entry.texts.push_back({ xdbf::LanguageName(in), text(in, a.label), text(in, a.description),
                                        text(in, a.unachieved) });
            named.push_back(std::move(entry));
        }
    }
    LOGI("achievement: %zu achievements of %uG in %zu languages, %s for this run; %zu earned (%uG) in %s",
         list.size(), total, languages.size(), xdbf::LanguageName(language), earned.size(), earnedScore,
         g_store.File().string().c_str());

    // The files are the app's and PortZone's, not the title's: written beside
    // the start rather than in its way.
    std::thread([folder, names = FormatNames(T_TITLE_ID, named), pictures = std::move(pictures)] {
        WriteNames(folder, names, pictures);
    }).detach();
}

void achievements::Earned(uint32_t user, uint32_t id)
{
    Known known;
    {
        std::lock_guard guard(g_lock);
        const auto found = g_known.find(id);
        if (found != g_known.end()) known = found->second;
        else if (!g_known.empty())
        {
            LOGW("achievement: %u is not one of the title's (player %u); not recorded", id, user);
            return;
        }
    }
    if (g_store.Add(id, FileTimeNow()) == Store::Added::kAlready)
    {
        LOGI("achievement: %u already earned", id);
        return;
    }
    LOGI("achievement: %u %s %uG unlocked", id, known.name.c_str(), known.gamerscore);
    Announce(id, known);
}

bool achievements::ConsoleLine(const char* line)
{
    constexpr char kCommand[] = "achievement ";
    if (std::strncmp(line, kCommand, sizeof kCommand - 1) != 0) return false;
    char* end = nullptr;
    const unsigned long id = std::strtoul(line + sizeof kCommand - 1, &end, 10);
    if (end == line + sizeof kCommand - 1) { LOGW("console: achievement wants an id (achievement 192)"); return true; }
    LOGI("console: achievement %lu, as if the title had earned it", id);
    Earned(0, uint32_t(id));
    return true;
}
