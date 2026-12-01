#include "report.h"
#include "../../runtime/switch/home.h"

#include <switch.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstring>
#include <ctime>

#ifndef AW_NX_VERSION
#define AW_NX_VERSION "0"
#endif

namespace
{
    const char* ReportFile() { return home::At("report.txt"); }

    // The last `bytes` of a file from the start of a line; empty without it.
    std::string Tail(const char* path, long bytes)
    {
        FILE* file = std::fopen(path, "rb");
        if (!file) return "";
        std::fseek(file, 0, SEEK_END);
        const long size = std::ftell(file);
        const long from = size > bytes ? size - bytes : 0;
        std::string text(size_t(size - from), '\0');
        std::fseek(file, from, SEEK_SET);
        text.resize(std::fread(text.data(), 1, text.size(), file));
        std::fclose(file);
        if (from > 0)
            if (const size_t line = text.find('\n'); line != std::string::npos) text.erase(0, line + 1);
        return text;
    }

    std::string Size(const char* path)
    {
        struct stat st{};
        if (stat(path, &st) != 0) return "missing";
        char text[32];
        std::snprintf(text, sizeof text, "%.1f MB", double(st.st_size) / (1024.0 * 1024.0));
        return text;
    }
}

report::Console report::Read()
{
    Console console;
    if (R_SUCCEEDED(setsysInitialize()))
    {
        SetSysFirmwareVersion firmware{};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&firmware))) console.firmware = firmware.display_version;
        setsysExit();
    }
    if (R_SUCCEEDED(splInitialize()))
    {
        u64 value = 0;
        // Atmosphère's own item: its version, a byte each from the top.
        if (R_SUCCEEDED(splGetConfig(SplConfigItem(65000), &value)))
        {
            char text[32];
            std::snprintf(text, sizeof text, "%u.%u.%u", unsigned(value >> 56 & 0xFF), unsigned(value >> 48 & 0xFF),
                          unsigned(value >> 40 & 0xFF));
            console.atmosphere = text;
        }
        if (R_SUCCEEDED(splGetConfig(SplConfigItem_HardwareType, &value)))
        {
            static const char* const kModels[] = { "Switch (2017)", "Copper", "Switch Lite", "Switch (2019)",
                                                   "Calcio", "Switch OLED" };
            console.model = value < sizeof kModels / sizeof *kModels ? kModels[value] : "model " + std::to_string(value);
        }
        splExit();
    }
    const AppletType type = appletGetAppletType();
    console.application = type == AppletType_Application || type == AppletType_SystemApplication;
    u64 total = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0))) console.memory = total;
    return console;
}

std::string report::Write(const Console& console, const content::Found& found, const std::vector<std::string>& env)
{
    mkdir(home::At(""), 0777);
    FILE* file = std::fopen(ReportFile(), "w");
    if (!file) return std::string(ReportFile()) + " could not be written.";
    const std::time_t now = std::time(nullptr);
    char when[64] = "";
    std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", std::localtime(&now));
    std::fprintf(file, "aw-nx %s report, %s (the console's clock)\n\n", AW_NX_VERSION, when);
    std::fprintf(file, "Folder:         %s\n", home::At(""));
    std::fprintf(file, "Console:        %s, firmware %s, %s\n", console.model.empty() ? "?" : console.model.c_str(),
                 console.firmware.empty() ? "?" : console.firmware.c_str(),
                 console.atmosphere.empty() ? "no Atmosphere" : ("Atmosphere " + console.atmosphere).c_str());
    std::fprintf(file, "Started:        %s, %.2f GB of memory\n",
                 console.application ? "as a game (holding R)" : "from the album or an applet",
                 double(console.memory) / (1024.0 * 1024.0 * 1024.0));
    std::fprintf(file, "Game files:     campaign %s, multiplayer %s\n", found.campaign ? "yes" : "MISSING",
                 found.multiplayer ? "yes" : "MISSING");
    std::fprintf(file, "Title update:   %s\n", found.titleUpdate.empty() ? "none" : found.titleUpdate.c_str());
    std::string packs;
    for (const content::MapPack& p : found.mapPacks) packs += (packs.empty() ? "" : ", ") + std::to_string(p.number);
    std::fprintf(file, "Map packs:      %s\n", packs.empty() ? "none" : packs.c_str());
    std::string compat;
    for (int n = 1; n <= 6; n++) compat += found.compatibility[n] ? std::to_string(n) : "-";
    std::fprintf(file, "Compatibility:  %s (%zu packages in all)\n", compat.c_str(), found.packages);
    std::fprintf(file, "Programs:       aw.nro %s, awmp.nro %s, awmp17.nro %s\n", Size(home::At("bin/aw.nro")).c_str(),
                 Size(home::At("bin/awmp.nro")).c_str(), Size(home::At("bin/awmp17.nro")).c_str());
    std::fprintf(file, "\nSettings (.env, the relay password left out):\n");
    for (const std::string& line : env)
        if (line.rfind("MW2_SERVER_PASSWORD=", 0) != 0) std::fprintf(file, "  %s\n", line.c_str());
    const struct
    {
        const char* name;
        const char* path;
        long bytes;
    } logs[] = {
        { "exit.txt: how the game last ended", home::At("exit.txt"), 16 * 1024 },
        { "aw.log: the last run, its end", home::At("aw.log"), 48 * 1024 },
        { "aw-previous.log: the run before, its end", home::At("aw-previous.log"), 16 * 1024 },
    };
    for (const auto& log : logs)
    {
        const std::string text = Tail(log.path, log.bytes);
        std::fprintf(file, "\n---- %s ----\n%s", log.name, text.empty() ? "(none)\n" : text.c_str());
        if (!text.empty() && text.back() != '\n') std::fputc('\n', file);
    }
    return std::fclose(file) == 0 ? "" : std::string(ReportFile()) + " could not be written.";
}
