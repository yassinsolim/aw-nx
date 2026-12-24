// What happens to a save package when the process ends while the title is
// writing it (runtime/kernel/save_package.h, used by content.cpp).
//
// The title replaces its save by mounting the package emptied, writing
// savegame.svg into it and closing it. The previous package is kept as
// "<name>.bak". If the process ends between the mount and the close (HOME
// menu close, power loss, a crash), the package holds a partial save. These
// check that the next run puts the previous save back in that case, and only
// in that case: a save that was closed is kept, a first save with no backup is
// left alone, and a backup is never used once a newer save has been finished.
//
// Each "run" is the sequence of calls content.cpp makes; a process dying is
// simply the calls that would follow not being made.
//
// Build with -DMW2_TESTS=ON and run; it needs no game files and writes only
// under a temporary directory of its own.
#include "kernel/save_package.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
namespace sp = kernel::savepackage;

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

    void Put(const fs::path& path, const std::string& bytes)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << bytes;
    }

    std::string Get(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in) return "<missing>";
        return std::string(std::istreambuf_iterator<char>(in), {});
    }

    fs::path Marker(const fs::path& package)
    {
        fs::path marker = package;
        marker += ".writing";
        return marker;
    }

    // XamContentCreateEx with "create always" on a package: what was there is
    // kept aside and the name is mounted empty.
    void BeginSave(const fs::path& package)
    {
        sp::Recover(package);
        if (fs::is_directory(package)) sp::Rotate(package);
        fs::create_directories(package);
        sp::MarkWriting(package);
    }

    // XamContentClose.
    void EndSave(const fs::path& package) { sp::MarkWritten(package); }

    // Opening the package for reading on the next run (XamContentCreateEx with
    // "open existing").
    std::string Load(const fs::path& package)
    {
        sp::Recover(package);
        return Get(package / "savegame.svg");
    }

    fs::path Fresh(const fs::path& root, const char* name)
    {
        const fs::path dir = root / name;
        fs::remove_all(dir);
        fs::create_directories(dir);
        return dir / "save_0000";
    }

    // The case being fixed: the process ends with the new save half written.
    void CutOffWrite(const fs::path& root)
    {
        const fs::path package = Fresh(root, "cutoff");
        BeginSave(package);
        Put(package / "savegame.svg", "OLD SAVE, WHOLE");
        EndSave(package);

        BeginSave(package);
        Put(package / "savegame.svg", "NEW SA");    // ... and the process ends

        // Next run.
        Check(Load(package) == "OLD SAVE, WHOLE",
              "a save cut off before close is replaced by the previous one, got \"" +
                  Get(package / "savegame.svg") + "\"");
        Check(!fs::exists(Marker(package)), "no marker is left after recovery");
        Check(!fs::exists(sp::Backup(package)), "the backup was moved back, not copied");

        // And the recovered save is a normal one from then on.
        BeginSave(package);
        Put(package / "savegame.svg", "THIRD");
        EndSave(package);
        Check(Load(package) == "THIRD", "after recovery the next finished save is read");
        Check(Get(sp::Backup(package) / "savegame.svg") == "OLD SAVE, WHOLE",
              "after recovery the backup is the recovered save");
    }

    // A save that reached close is the one read, never the backup.
    void FinishedWrite(const fs::path& root)
    {
        const fs::path package = Fresh(root, "finished");
        BeginSave(package);
        Put(package / "savegame.svg", "FIRST");
        EndSave(package);
        BeginSave(package);
        Put(package / "savegame.svg", "SECOND");
        EndSave(package);

        Check(!fs::exists(Marker(package)), "a closed save leaves no marker");
        Check(Load(package) == "SECOND", "a closed save is the one read");
        Check(Get(sp::Backup(package) / "savegame.svg") == "FIRST",
              "a closed save keeps the previous one as the backup");
    }

    // The first save ever is cut off: there is nothing to go back to, and the
    // package is left for the title to judge.
    void FirstSaveCutOff(const fs::path& root)
    {
        const fs::path package = Fresh(root, "first");
        BeginSave(package);
        Put(package / "savegame.svg", "PART");

        Check(Load(package) == "PART", "with no backup the partial package is left as it is");
        Check(!fs::exists(Marker(package)), "with no backup the marker is dropped");
        Check(!fs::exists(sp::Backup(package)), "with no backup none is invented");
    }

    // Saves of one package: the newest finished one wins over a backup that is
    // older, even after several runs.
    void OldBackupNotReused(const fs::path& root)
    {
        const fs::path package = Fresh(root, "older");
        BeginSave(package);
        Put(package / "savegame.svg", "A");
        EndSave(package);
        BeginSave(package);
        Put(package / "savegame.svg", "B");
        EndSave(package);

        for (int run = 0; run < 3; run++)
            Check(Load(package) == "B", "a finished save is read on every later run");
    }

    // A marker from a dead run, but "<name>.bak" is a file rather than a
    // package: it is not put over the save, and nothing is deleted.
    void BackupNotAPackage(const fs::path& root)
    {
        const fs::path package = Fresh(root, "notdir");
        BeginSave(package);
        Put(package / "savegame.svg", "PART");
        Put(sp::Backup(package), "not a package");

        Check(Load(package) == "PART", "a backup that is not a package is not moved over the save");
        Check(Get(sp::Backup(package)) == "not a package", "a backup that is not a package is left alone");
    }
}

int main()
{
    const fs::path root = fs::temp_directory_path() / "aw-save-package-test";
    fs::remove_all(root);
    fs::create_directories(root);

    CutOffWrite(root);
    FinishedWrite(root);
    FirstSaveCutOff(root);
    OldBackupNotReused(root);
    BackupNotAPackage(root);

    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures ? 1 : 0;
}
