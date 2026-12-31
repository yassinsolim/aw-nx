#pragma once
// .env: one NAME=value a line. Lines the launcher does not manage stay as
// they are, in their order; an empty value is no line at all, which is
// how the runtime reads one (env::Text). Apart from main.cpp, so that
// tests/launcher_env_test.cpp can build it without libnx.
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace launcher
{
    struct Env
    {
        std::vector<std::string> lines;

        // A save stopped between its renames (see Save) leaves the settings
        // only in "<path>.bak".
        void Load(const char* path)
        {
            lines.clear();
            FILE* file = std::fopen(path, "r");
            if (!file) file = std::fopen((std::string(path) + ".bak").c_str(), "r");
            if (!file) return;
            char buffer[1024];
            while (std::fgets(buffer, sizeof buffer, file))
            {
                std::string line = buffer;
                // An editor that saves "UTF-8 with BOM" puts EF BB BF in front
                // of the first line, which would then not start with its key.
                if (lines.empty() && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
                if (line == buffer && !line.empty() && line.back() != '\n')
                {
                    // fgets stopped for the 1023 bytes being full, not for a
                    // line's end: the next read is the line's rest, not a
                    // line of its own. A relay's address a player pasted, or
                    // anything longer than a screen, comes in two reads.
                    while (std::fgets(buffer, sizeof buffer, file))
                    {
                        line += buffer;
                        if (!line.empty() && line.back() == '\n') break;
                    }
                }
                while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
                lines.push_back(line);
            }
            std::fclose(file);
        }

        int Find(const char* key) const
        {
            const size_t length = std::strlen(key);
            for (size_t i = 0; i < lines.size(); i++)
                if (lines[i].size() > length && lines[i].compare(0, length, key) == 0 && lines[i][length] == '=')
                    return int(i);
            return -1;
        }

        bool Has(const char* key) const { return Find(key) >= 0; }

        std::string Get(const char* key, const std::string& fallback) const
        {
            const int at = Find(key);
            return at < 0 ? fallback : lines[size_t(at)].substr(std::strlen(key) + 1);
        }

        void Set(const char* key, const std::string& value)
        {
            const int at = Find(key);
            if (value.empty())
            {
                if (at >= 0) lines.erase(lines.begin() + at);
                return;
            }
            const std::string line = std::string(key) + "=" + value;
            if (at >= 0) lines[size_t(at)] = line;
            else lines.push_back(line);
        }

        // The launcher saves at every start of the game and every change of a
        // setting. Written in place, a save that did not finish (the power
        // gone, the SD card full) emptied the file: the name, the relay's
        // password and every choice. So the new contents go to "<path>.tmp"
        // first, and take the name only when they are whole. A rename does
        // not replace a file on the Switch, so the old one is moved to
        // "<path>.bak" first and Load falls back to it: the same steps as
        // kernel::WriteFileAtomically (runtime/kernel/durable.cpp).
        bool Save(const char* folder, const char* path) const
        {
            mkdir(folder, 0777);
            const std::string temporary = std::string(path) + ".tmp";
            const std::string backup = std::string(path) + ".bak";
            FILE* file = std::fopen(temporary.c_str(), "w");
            if (!file) return false;
            bool ok = true;
            for (const std::string& line : lines)
                ok = std::fprintf(file, "%s\n", line.c_str()) >= 0 && ok;
            ok = std::fflush(file) == 0 && ok;
            ok = fsync(fileno(file)) == 0 && ok;
            ok = std::fclose(file) == 0 && ok;
            if (!ok)
            {
                std::remove(temporary.c_str());
                return false;
            }
            // The backup goes only when there is a file to take its place: after
            // a save stopped between its renames it is the only copy, and
            // removing it first would leave nothing if this save stopped too.
            struct stat st{};
            bool moved = false;
            if (stat(path, &st) == 0)
            {
                std::remove(backup.c_str());
                moved = std::rename(path, backup.c_str()) == 0;
            }
            if (std::rename(temporary.c_str(), path) == 0) return true;
            if (moved) std::rename(backup.c_str(), path);
            std::remove(temporary.c_str());
            return false;
        }
    };

    // What the player is told when a save of .env was not made. The launcher
    // stays where it is to show it: the game reads .env when it starts, so
    // starting on the settings of an earlier save would give a game the
    // player did not choose.
    inline std::string NotSaved(const char* path)
    {
        return std::string(path) + " could not be written (is the SD card full or write-protected?). "
               "Your settings are as they were; free some space and try again.";
    }

    // What Start does with the settings before it hands over to the game:
    // they are saved, and "" says they are on the card, else the message for
    // the player.
    inline std::string SaveForStart(const Env& env, const char* folder, const char* path)
    {
        return env.Save(folder, path) ? std::string() : NotSaved(path);
    }
}
