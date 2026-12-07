#pragma once
// A film's file read ahead of the title (MW2_FILM_READAHEAD; kernel/files.cpp).
//
// Bink reads a film 128 KB at a time as it plays, on its "Bink IO" thread,
// from the same card the title loads a level from. While the second mission's
// level loaded (`devmap recovery`: its fastfiles and image packs come out of
// the install disc's package on the SD card, 256 KB a read) the film's own
// reads took 100 to 180 ms instead of 3 to 5 (console, 7 Dec), and the film
// stood still 70 to 80 times for 0.1 to 1 s while its sound broke off. So a
// film with sound is read ahead here, on a thread of its own and in larger
// pieces, a window of it held in memory, and the title's reads are answered
// from memory; the card is asked only for what the window does not hold yet.
//
// The window follows the title: pieces it has read past are let go, and a read
// that is not all in memory (the film's first moments, a jump) goes to the
// card as before and moves the window there. The thread holds no lock while it
// reads, and ends by itself once the file is closed. Kept apart from the
// runtime so tests/film_ahead_test.cpp checks it on a PC with a reader of its
// own.
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace filmahead
{
    // MW2_FILM_READAHEAD=<MB>: unset or empty, kDefaultMB; 0, off; else the
    // window, kMostMB at most.
    inline constexpr uint32_t kDefaultMB = 0;
    inline constexpr uint32_t kMostMB = 64;
    inline uint32_t WindowMB(const char* setting)
    {
        if (!setting || !*setting) return kDefaultMB;
        char* end = nullptr;
        const unsigned long mb = std::strtoul(setting, &end, 10);
        if (end == setting) return kDefaultMB;
        return uint32_t(std::min<unsigned long>(mb, kMostMB));
    }

    // The bytes the card is asked for at a time: twice the title's own pieces,
    // so the film takes its turn at the card half as often.
    inline constexpr uint32_t kPieceBytes = 512u * 1024u;

    // [at, at + size) of the file, from a descriptor of the reader's own; the
    // bytes it read.
    using Reader = std::function<size_t(uint64_t at, void* out, size_t size)>;

    struct Counts
    {
        uint64_t takes = 0;        // the title's reads asked of the window
        uint64_t fromMemory = 0;   // ... answered from it
        uint64_t pieces = 0;       // pieces read ahead
        uint64_t bytes = 0;        // and their bytes
        double readMs = 0.0;       // the card's time for them
        double slowestMs = 0.0;    // the slowest piece
        bool failed = false;       // the card answered short: no more reading ahead
    };

    class Window
    {
    public:
        // `size`: the file's length; `from`: where the title reads next;
        // `window`: how far ahead of it to hold. `started(true)` runs on the
        // thread as it begins and `started(false)` as it ends (the runtime
        // names the thread there).
        Window(Reader reader, uint64_t size, uint64_t from, uint64_t window, uint32_t piece = kPieceBytes,
               std::function<void(bool)> started = {})
            : state_(std::make_shared<State>())
        {
            State& s = *state_;
            s.reader = std::move(reader);
            s.size = size;
            s.want = std::min(from, size);
            s.window = std::max<uint64_t>(window, piece);
            s.piece = std::max<uint32_t>(piece, 4096);
            std::thread([state = state_, started = std::move(started)] {
                if (started) started(true);
                Run(*state);
                if (started) started(false);
            }).detach();
        }

        // The thread is told to stop; it ends once its read in progress is.
        ~Window()
        {
            {
                std::lock_guard held(state_->lock);
                state_->stop = true;
                state_->held.clear();
            }
            state_->wake.notify_all();
        }

        Window(const Window&) = delete;
        Window& operator=(const Window&) = delete;

        // The title reads [at, at + size): true, with the bytes in `out` and
        // their count in `got`, when the window holds all of them (to the
        // file's end); false, and the title reads the card. Either way the
        // window moves on to where the title will read next.
        bool Take(uint64_t at, void* out, size_t size, size_t& got)
        {
            State& s = *state_;
            std::unique_lock held(s.lock);
            s.counts.takes++;
            got = 0;
            const uint64_t end = std::min<uint64_t>(at + size, s.size);
            bool all = at < end;
            for (uint64_t p = at / s.piece; all && p * s.piece < end; p++)
            {
                const auto it = s.held.find(p);
                all = it != s.held.end() && p * s.piece + it->second.size() >= std::min<uint64_t>(end, (p + 1) * s.piece);
            }
            if (all)
            {
                for (uint64_t pos = at; pos < end;)
                {
                    const uint64_t p = pos / s.piece;
                    const std::vector<uint8_t>& bytes = s.held.at(p);
                    const uint64_t within = pos - p * s.piece;
                    const size_t n = size_t(std::min<uint64_t>(end - pos, bytes.size() - within));
                    std::memcpy(static_cast<uint8_t*>(out) + (pos - at), bytes.data() + within, n);
                    pos += n;
                }
                got = size_t(end - at);
                s.counts.fromMemory++;
            }
            // What the title has read past is let go; the thread fills on.
            s.want = all ? end : std::min<uint64_t>(at + size, s.size);
            s.held.erase(s.held.begin(), s.held.lower_bound(s.want / s.piece));
            held.unlock();
            s.wake.notify_all();
            return all;
        }

        Counts Totals() const
        {
            std::lock_guard held(state_->lock);
            return state_->counts;
        }

        // What the window holds now, in bytes (the tests' look inside).
        uint64_t HeldBytes() const
        {
            std::lock_guard held(state_->lock);
            uint64_t bytes = 0;
            for (const auto& [index, piece] : state_->held) bytes += piece.size();
            return bytes;
        }

    private:
        struct State
        {
            Reader reader;
            uint64_t size = 0, want = 0, window = 0;
            uint32_t piece = kPieceBytes;
            std::map<uint64_t, std::vector<uint8_t>> held;   // by piece number
            Counts counts;
            bool stop = false;
            mutable std::mutex lock;
            std::condition_variable wake;
        };

        // The first piece from the title's place on that the window does not
        // hold, while the window is not full; read without the lock.
        static void Run(State& s)
        {
            std::unique_lock held(s.lock);
            while (!s.stop && !s.counts.failed)
            {
                const uint64_t pieces = (s.size + s.piece - 1) / s.piece;
                const uint64_t first = s.want / s.piece;
                const uint64_t last = std::min<uint64_t>(pieces, (s.want + s.window + s.piece - 1) / s.piece);
                uint64_t next = first;
                while (next < last && s.held.count(next)) next++;
                if (next >= last)
                {
                    s.wake.wait(held);
                    continue;
                }
                const uint64_t at = next * s.piece;
                const size_t size = size_t(std::min<uint64_t>(s.piece, s.size - at));
                held.unlock();
                std::vector<uint8_t> bytes(size);
                const auto began = std::chrono::steady_clock::now();
                const size_t got = s.reader(at, bytes.data(), size);
                const double ms =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
                held.lock();
                if (got != size)
                {
                    s.counts.failed = true;
                    break;
                }
                s.counts.pieces++;
                s.counts.bytes += size;
                s.counts.readMs += ms;
                s.counts.slowestMs = std::max(s.counts.slowestMs, ms);
                // Kept only while the title has not read past it.
                if (!s.stop && next >= s.want / s.piece) s.held.emplace(next, std::move(bytes));
            }
        }

        std::shared_ptr<State> state_;
    };
}
