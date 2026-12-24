#pragma once
// .env: one NAME=value a line. Lines the launcher does not manage stay as
// they are, in their order; an empty value is no line at all, which is
// how the runtime reads one (env::Text). Apart from main.cpp, so that
// tests/launcher_env_test.cpp can build it without libnx.
#include <sys/stat.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace launcher
{
    struct Env
    {
        std::vector<std::string> lines;

        void Load(const char* path)
        {
            lines.clear();
            FILE* file = std::fopen(path, "r");
            if (!file) return;
            char buffer[1024];
            while (std::fgets(buffer, sizeof buffer, file))
            {
                std::string line = buffer;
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

        bool Save(const char* folder, const char* path) const
        {
            mkdir(folder, 0777);
            FILE* file = std::fopen(path, "w");
            if (!file) return false;
            for (const std::string& line : lines) std::fprintf(file, "%s\n", line.c_str());
            return std::fclose(file) == 0;
        }
    };
}
