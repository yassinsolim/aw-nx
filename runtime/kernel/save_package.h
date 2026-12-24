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
// Keeping it is half the job; the other half is knowing when to use it. The
// save is the title's own format and there is no way from here to tell a
// truncated one from a short one, but there is no need to: an emptied package
// is marked "<name>.writing" (beside it, where the title never looks) until
// the title closes it. A marker found by a later run means the process ended
// inside the write, and the backup goes back over what it left.
//
// Free of the guest and of the log, so tests/save_package_test.cpp can build
// against it on its own; content.cpp says in the log what was done.
#include "durable.h"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

namespace kernel::savepackage
{
    inline std::filesystem::path Backup(const std::filesystem::path& package)
    {
        std::filesystem::path backup = package;
        backup += ".bak";
        return backup;
    }

    inline std::filesystem::path Marker(const std::filesystem::path& package)
    {
        std::filesystem::path marker = package;
        marker += ".writing";
        return marker;
    }

    // The previous package's contents, moved aside when a cut-off save was
    // replaced by the backup: kept, one generation deep, so that a recovery
    // that should not have happened can still be undone by hand.
    inline std::filesystem::path Partial(const std::filesystem::path& package)
    {
        std::filesystem::path partial = package;
        partial += ".partial";
        return partial;
    }

    // Whether two mounts name one package. Case is ignored: the SD card's FAT
    // or exFAT and Android's shared storage treat "SAVE" and "save" as one
    // directory, so a run's own mark must be recognised under either.
    inline bool SamePackage(const std::filesystem::path& a, const std::filesystem::path& b)
    {
        const std::string x = a.lexically_normal().generic_string();
        const std::string y = b.lexically_normal().generic_string();
        if (x.size() != y.size()) return false;
        for (size_t i = 0; i < x.size(); i++)
            if (std::tolower(static_cast<unsigned char>(x[i])) != std::tolower(static_cast<unsigned char>(y[i])))
                return false;
        return true;
    }

    enum class Rotated
    {
        Kept,       // the previous package is now "<name>.bak"
        Emptied,    // it could not be moved, and was emptied in place
    };

    // Clears the name for the new save, keeping what was there as the backup.
    // `ec` says why it could not be kept, when it could not.
    inline Rotated Rotate(const std::filesystem::path& package, std::error_code& ec)
    {
        namespace fs = std::filesystem;
        const fs::path backup = Backup(package);
        fs::remove_all(backup, ec);
        ec.clear();
        fs::rename(package, backup, ec);
        if (!ec)
        {
            // On storage before the mark is: a mark that outlives a power cut
            // while the rename does not would put the generation before this
            // one over the newest whole save.
            SyncDirectory(package.parent_path());
            return Rotated::Kept;
        }

        // Could not move it aside, and the title still needs the name empty.
        std::error_code ignored;
        fs::remove_all(package, ignored);
        return Rotated::Emptied;
    }

    inline Rotated Rotate(const std::filesystem::path& package)
    {
        std::error_code ec;
        return Rotate(package, ec);
    }

    // The package is mounted empty for a new save. The marker is on storage
    // before the title writes a byte, so no ending of the process can leave a
    // partial save without one.
    inline bool MarkWriting(const std::filesystem::path& package)
    {
        std::FILE* f = std::fopen(Marker(package).string().c_str(), "wb");
        if (!f) return false;
        const bool ok = std::fputc('1', f) != EOF && SyncStream(f);
        const bool closed = std::fclose(f) == 0;
        SyncDirectory(package.parent_path());
        return closed && ok;
    }

    // The title has closed the package: the save in it is whole. Its entries
    // reach storage before the mark goes, and the mark's removal is itself
    // synced: a removal lost to a power cut would make the next run put the
    // backup over this finished save.
    inline bool MarkWritten(const std::filesystem::path& package)
    {
        std::error_code ec;
        SyncDirectory(package);
        const bool removed = std::filesystem::remove(Marker(package), ec) || !ec;
        SyncDirectory(package.parent_path());
        return removed && !std::filesystem::exists(Marker(package), ec);
    }

    enum class Recovered
    {
        Nothing,    // the last save of this package was finished
        Restored,   // it was cut off; the backup is the package again
        Dropped,    // it was cut off with no backup to go back to; left as is
        Failed,     // it was cut off and the backup could not be moved back
    };

    // Before a package is mounted: puts the previous save back if the last one
    // written was never closed. Not for a package this process is writing now.
    inline Recovered Recover(const std::filesystem::path& package, std::error_code& ec)
    {
        namespace fs = std::filesystem;
        ec.clear();
        const fs::path marker = Marker(package);
        if (!fs::exists(marker, ec)) return Recovered::Nothing;

        const fs::path backup = Backup(package);
        if (!fs::is_directory(backup, ec))
        {
            fs::remove(marker, ec);
            return Recovered::Dropped;
        }

        // Move the partial save out of the way first, so that ending here too
        // still leaves the backup under its own name for the next try.
        const fs::path partial = Partial(package);
        fs::remove_all(partial, ec);
        ec.clear();
        if (fs::exists(package)) fs::rename(package, partial, ec);
        if (ec) return Recovered::Failed;
        fs::rename(backup, package, ec);
        if (ec)
        {
            // Leave things as they were found, for the next run to try again.
            std::error_code ignored;
            if (fs::exists(partial, ignored)) fs::rename(partial, package, ignored);
            return Recovered::Failed;
        }

        // The renames are on storage before the mark goes. The cut-off package
        // stays as "<name>.partial" until the next recovery or a delete.
        SyncDirectory(package.parent_path());
        std::error_code ignored;
        fs::remove(marker, ignored);
        SyncDirectory(package.parent_path());
        return Recovered::Restored;
    }

    inline Recovered Recover(const std::filesystem::path& package)
    {
        std::error_code ec;
        return Recover(package, ec);
    }
}
