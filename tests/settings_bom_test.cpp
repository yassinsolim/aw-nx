// runtime/settings.cpp reads the file .env into the environment. A player
// edits it by hand, and a PC editor that saves "UTF-8 with BOM" (older
// Notepad's "UTF-8") puts the three bytes EF BB BF in front of the first
// line. That line is a setting like any other and must still be read.
#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
    int failures = 0;
    int checks = 0;

    void Check(bool ok, const char* what)
    {
        checks++;
        if (!ok) { std::printf("FAIL: %s\n", what); failures++; }
    }

    std::string Get(const char* name)
    {
        const char* value = std::getenv(name);
        return value ? value : "";
    }

    void Clear(const char* name)
    {
#ifdef _WIN32
        _putenv_s(name, "");
#else
        unsetenv(name);
#endif
    }
}

int main()
{
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "aw-nx-settings-bom-test.env";
    Clear("MW2_BOM_FIRST");
    Clear("MW2_BOM_SECOND");
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "\xEF\xBB\xBF" << "MW2_BOM_FIRST=0\r\nMW2_BOM_SECOND=1\r\n";
    }
    const std::string set = settings::Load(file);
    Check(Get("MW2_BOM_SECOND") == "1", "the second line of a file with a byte order mark is read");
    Check(Get("MW2_BOM_FIRST") == "0", "and so is the first, which the mark is in front of");
    Check(set == "MW2_BOM_FIRST=0 MW2_BOM_SECOND=1", "and the log lists both without the mark");

    // The same file without the mark is read as before.
    Clear("MW2_BOM_FIRST");
    Clear("MW2_BOM_SECOND");
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "MW2_BOM_FIRST=0\nMW2_BOM_SECOND=1\n";
    }
    settings::Load(file);
    Check(Get("MW2_BOM_FIRST") == "0" && Get("MW2_BOM_SECOND") == "1", "a file with no mark is read as before");

    std::error_code ignored;
    std::filesystem::remove(file, ignored);
    std::printf("settings bom: %d of %d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
