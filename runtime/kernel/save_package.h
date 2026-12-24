#pragma once
// A save package being replaced (content.cpp, XamContentCreateEx).
//
// The title saves by asking for its package emptied ("create always" or
// "truncate"), creating its file in it, writing it and closing the package:
// a checkpoint's megabyte takes tens of milliseconds on an SD card, and every
// checkpoint is written (checkpoint_save.cpp). Deleting the old package first
// is what the console does, but it opens a window as long as that write in
// which the player has no save at all, and here the process can end inside it:
// the HOME menu's close, a flat battery, Android's low memory killer. So the
// old package moves aside, one generation deep, as "<name>.bak".
//
// Free of the guest and of the log, so tests/save_package_test.cpp can build
// against it on its own; content.cpp says in the log what was done.
#include <filesystem>

namespace kernel::savepackage
{
    inline std::filesystem::path Backup(const std::filesystem::path& package)
    {
        std::filesystem::path backup = package;
        backup += ".bak";
        return backup;
    }

    enum class Rotated
    {
        Kept,       // the previous package is now "<name>.bak"
        Emptied,    // it could not be moved, and was emptied in place
    };

    // Clears the name for the new save, keeping what was there as the backup.
    inline Rotated Rotate(const std::filesystem::path& package)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path backup = Backup(package);
        fs::remove_all(backup, ec);
        ec.clear();
        fs::rename(package, backup, ec);
        if (!ec) return Rotated::Kept;

        // Could not move it aside, and the title still needs the name empty.
        ec.clear();
        fs::remove_all(package, ec);
        return Rotated::Emptied;
    }

    // The package is mounted empty for a new save.
    inline void MarkWriting(const std::filesystem::path&) {}

    // The title has closed the package: the save in it is whole.
    inline void MarkWritten(const std::filesystem::path&) {}

    enum class Recovered
    {
        Nothing,    // the last save of this package was finished
    };

    // Before a package is mounted: what the last run left of it. Nothing reads
    // the backup automatically: the save is the title's own format and there is
    // no way from here to tell a truncated one from a short one. Recovery is
    // renaming "<name>.bak" back over "<name>".
    inline Recovered Recover(const std::filesystem::path&) { return Recovered::Nothing; }
}
