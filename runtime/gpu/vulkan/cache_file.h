#pragma once
// The pipeline cache's file: how it is replaced, and what a start makes of what
// a run that ended in the middle of that left beside it. The steps alone, over
// a handful of file operations (`Files`), so that the test can end a run at
// any of them (tests/pipeline_cache_test.cpp); pipeline.cpp gives them the
// real files (StdFiles).
//
// The rule: from the first file a run ever finishes, the card holds a whole
// cache at every instant, the one that was there or the one that was being
// written, and never a torn one under a name a start reads.
//
//   * Replace writes `<path>.partial`, a piece at a time, has it pushed to
//     the card and closed, and only then puts it where `<path>` is. Before
//     every piece it asks whether to go on: the Switch's close from the HOME
//     menu has a few seconds for the write and a card that may be busy, and a
//     write given up is removed, with `<path>` as it was.
//   * A `.partial` is never a cache, whatever it looks like: a file can have
//     its whole length before its last bytes are on the card, so one a dead
//     run left is removed by the next start (Settle) and `<path>` read as it
//     was.
//   * Where the file system will not rename over a file that is there
//     (Horizon's), `<path>` has to be removed first, and a run that ended
//     then would have left no cache at all. So the finished `.partial` is
//     first renamed `<path>.new`, which nothing is ever written to: a file of
//     that name is whole, and is the newest whole cache whether or not the
//     file it was to replace is still there. A start that finds one puts it
//     in place.
#include "../../kernel/durable.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

namespace vk::pipeline::cache_file
{
    // What reaches the card in one write. Small enough that the write is
    // asked whether to go on a few times a second however slow the card is
    // (3 MB a second under a level's own reads), large enough that the cost
    // of a write, which on the Switch's card is some milliseconds whatever its
    // size, is not paid often.
    constexpr size_t kPieceBytes = size_t(4) << 20;

    // Being written: never read.
    inline std::string PartialOf(const std::string& path) { return path + ".partial"; }
    // Written, pushed to the card and closed: whole, by its name.
    inline std::string FinishedOf(const std::string& path) { return path + ".new"; }

    enum class Wrote
    {
        Done,      // `<path>` is the new contents
        GivenUp,   // told to stop before a piece; `<path>` is as it was
        Failed,    // a step failed; `<path>` is as it was, see `whole`
    };

    struct Result
    {
        Wrote how = Wrote::Done;
        // The bytes that had reached the `.partial`.
        uint64_t bytes = 0;
        // Failed: the step, and what the file operation said of it.
        const char* step = "";
        std::string why;
        // Failed once the new cache was whole, where the file system will not
        // rename over a file: it is beside `<path>` as `.new`, and the next
        // start puts it in place.
        bool whole = false;
    };

    // The files as stdio and the standard library give them.
    class StdFiles
    {
    public:
        using Handle = std::FILE*;

        Handle Create(const std::string& path) { return Said(std::fopen(path.c_str(), "wb")); }
        bool Write(Handle f, const void* bytes, size_t size) { return Said(std::fwrite(bytes, 1, size, f) == size); }
        // To the card, not to the system's memory (durable.cpp has why).
        bool Flush(Handle f) { return Said(kernel::SyncStream(f)); }
        bool Close(Handle f) { return Said(std::fclose(f) == 0); }
        bool Exists(const std::string& path)
        {
            std::error_code ec;
            return std::filesystem::exists(path, ec);
        }
        uint64_t Size(const std::string& path)
        {
            std::error_code ec;
            const std::uintmax_t size = std::filesystem::file_size(path, ec);
            return ec ? 0 : uint64_t(size);
        }
        // True when nothing is there afterwards.
        bool Remove(const std::string& path)
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
            if (ec) m_why = ec.message();
            return !ec;
        }
        bool Rename(const std::string& from, const std::string& to)
        {
            std::error_code ec;
            std::filesystem::rename(from, to, ec);
            if (ec) m_why = ec.message();
            return !ec;
        }
        // What the last operation that failed said.
        const std::string& Why() const { return m_why; }

    private:
        template <class T>
        T Said(T ok)
        {
            if (!ok) m_why = std::generic_category().message(errno);
            return ok;
        }

        std::string m_why;
    };

    // `first` and then `rest` as the new contents of `path`, `pieceBytes` to
    // a write. `goOn()` is asked before every piece; false gives the write
    // up.
    template <class Files, class GoOn>
    Result Replace(Files& files, const std::string& path, const void* first, size_t firstBytes, const void* rest,
                   size_t restBytes, GoOn&& goOn, size_t pieceBytes = kPieceBytes)
    {
        Result result;
        const std::string partial = PartialOf(path);
        const auto failed = [&](const char* step) {
            result.how = Wrote::Failed;
            result.step = step;
            result.why = files.Why();
        };

        // Over whatever an earlier write left there.
        typename Files::Handle f = files.Create(partial);
        if (!f)
        {
            failed("it could not be made");
            return result;
        }
        const struct
        {
            const uint8_t* bytes;
            size_t size;
        } parts[2] = { { static_cast<const uint8_t*>(first), firstBytes },
                       { static_cast<const uint8_t*>(rest), restBytes } };
        for (const auto& part : parts)
            for (size_t at = 0; at < part.size;)
            {
                if (!goOn())
                {
                    files.Close(f);
                    files.Remove(partial);
                    result.how = Wrote::GivenUp;
                    return result;
                }
                const size_t piece = part.size - at < pieceBytes ? part.size - at : pieceBytes;
                if (!files.Write(f, part.bytes + at, piece))
                {
                    failed("the card did not take it");
                    files.Close(f);
                    files.Remove(partial);
                    return result;
                }
                at += piece;
                result.bytes += piece;
            }
        if (!files.Flush(f))
        {
            failed("it did not reach the card");
            files.Close(f);
            files.Remove(partial);
            return result;
        }
        if (!files.Close(f))
        {
            failed("it could not be closed");
            files.Remove(partial);
            return result;
        }

        // A finished copy a start could not put in place, if there is such
        // a file, goes first: this cache is the newer, and the next start
        // would take that one for the newest.
        const std::string finished = FinishedOf(path);
        if (files.Exists(finished) && !files.Remove(finished))
        {
            failed("a copy an earlier run finished beside it could not be removed");
            files.Remove(partial);
            return result;
        }
        // In place: over the file where the file system does that in one
        // step, as it does anywhere when no file is there yet.
        if (files.Rename(partial, path)) return result;
        // Horizon's: under its finished name first, and then the old file
        // gone and the new one in its place.
        if (!files.Rename(partial, finished))
        {
            failed("it could not be given its finished name");
            files.Remove(partial);
            return result;
        }
        result.whole = true;
        if (!files.Remove(path))
        {
            failed("the file it replaces could not be removed");
            return result;
        }
        if (!files.Rename(finished, path))
        {
            failed("it could not be put in place");
            return result;
        }
        result.whole = false;
        return result;
    }

    enum class Settled
    {
        Nothing,   // no `.new` was there
        TakenUp,   // a whole cache: it is `<path>` now
        Removed,   // a `.new` that is no cache of this device's: gone, `<path>` as it was
        Left,      // a whole cache that could not be put in place: it is still there
    };

    struct Found
    {
        // A `.partial` was there, a write a run did not finish, and was
        // removed: its size.
        bool unfinished = false;
        uint64_t unfinishedBytes = 0;
        // What became of a `.new`, and its size.
        Settled how = Settled::Nothing;
        uint64_t bytes = 0;
        std::string why;
    };

    // What a start does about what the last run left beside `<path>`, before
    // it reads it. `valid(file)` says whether a `.new` is a cache this device
    // can read at all (its header says so): one of another driver's is no
    // newer cache than none.
    template <class Files, class Valid>
    Found Settle(Files& files, const std::string& path, Valid&& valid)
    {
        Found found;
        const std::string partial = PartialOf(path), finished = FinishedOf(path);
        if (files.Exists(partial))
        {
            found.unfinished = true;
            found.unfinishedBytes = files.Size(partial);
            files.Remove(partial);
        }
        if (!files.Exists(finished)) return found;
        found.bytes = files.Size(finished);
        if (!valid(finished))
        {
            files.Remove(finished);
            found.how = Settled::Removed;
            return found;
        }
        if (files.Rename(finished, path) || (files.Remove(path) && files.Rename(finished, path)))
        {
            found.how = Settled::TakenUp;
            return found;
        }
        found.how = Settled::Left;
        found.why = files.Why();
        return found;
    }
}
