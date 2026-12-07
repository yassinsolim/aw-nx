// A film's file read ahead of the title (runtime/film_ahead.h), checked on a PC
// with a file of its own in memory:
//   * MW2_FILM_READAHEAD takes a whole number of megabytes, 64 at most; unset,
//     empty or not a number is the default, 0 is off;
//   * once the window has filled, the title's reads come from memory, byte for
//     byte the file's, each piece is read from the card once, and the window
//     holds no more than it was given;
//   * a read the window does not hold all of goes to the card, and the window
//     moves there: the film's first moments, a jump ahead;
//   * the file's end: a read past it gets what there is;
//   * a card that answers short stops the reading ahead, and the title's
//     reads go to the card from then on;
//   * the window can go while its thread is in the middle of a read.
#include "film_ahead.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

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

    // The card: a file whose every byte says where it is, how many reads it
    // was asked, and what it does wrong. The reader holds it too: the window's
    // thread may still be in a read when a check is over.
    struct Card
    {
        std::vector<uint8_t> file;
        std::atomic<int> reads{ 0 };
        std::atomic<int> delayMs{ 0 };
        std::atomic<uint64_t> shortFrom{ UINT64_MAX };   // reads from here on come back short
    };

    std::shared_ptr<Card> MakeCard(size_t size)
    {
        auto card = std::make_shared<Card>();
        card->file.resize(size);
        for (size_t i = 0; i < size; i++) card->file[i] = uint8_t((i * 2654435761u) >> 13);
        return card;
    }

    filmahead::Reader ReaderOf(const std::shared_ptr<Card>& card)
    {
        return [card](uint64_t at, void* out, size_t size) -> size_t {
            card->reads++;
            if (const int ms = card->delayMs.load()) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            if (at >= card->shortFrom.load() || at >= card->file.size()) return 0;
            const size_t n = std::min<size_t>(size, card->file.size() - size_t(at));
            std::memcpy(out, card->file.data() + at, n);
            return n;
        };
    }

    // Until `ready` or two seconds.
    template <typename F>
    bool WaitFor(F ready)
    {
        for (int i = 0; i < 400; i++)
        {
            if (ready()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return ready();
    }

    bool Same(const Card& card, uint64_t at, const std::vector<uint8_t>& got, size_t n)
    {
        return at + n <= card.file.size() && std::memcmp(card.file.data() + at, got.data(), n) == 0;
    }

    void Setting()
    {
        Check(filmahead::WindowMB(nullptr) == filmahead::kDefaultMB, "unset is the default");
        Check(filmahead::WindowMB("") == filmahead::kDefaultMB, "empty is the default");
        Check(filmahead::WindowMB("0") == 0, "0 is off");
        Check(filmahead::WindowMB("8") == 8, "8 is 8 MB");
        Check(filmahead::WindowMB("1000") == filmahead::kMostMB, "1000 is the most");
        Check(filmahead::WindowMB("eight") == filmahead::kDefaultMB, "a word is the default");
    }

    // Bink's reads: 128 KB at a time, one after the other, from the header on.
    void Sequential()
    {
        const auto card = MakeCard(6u << 20);
        const uint64_t size = card->file.size();
        constexpr uint32_t kPiece = 64u << 10;
        constexpr uint64_t kWindow = 1u << 20;
        filmahead::Window window(ReaderOf(card), size, 44, kWindow, kPiece);
        Check(WaitFor([&] { return window.HeldBytes() >= kWindow - kPiece; }), "the window fills");
        Check(window.HeldBytes() <= kWindow + kPiece, "the window holds no more than it was given");
        std::vector<uint8_t> out(128u << 10);
        uint64_t at = 44;
        int fromMemory = 0, reads = 0;
        bool same = true, bounded = true;
        while (at < size)
        {
            // The title takes its time between reads, as a film does.
            WaitFor([&] { return window.HeldBytes() >= std::min<uint64_t>(kWindow - kPiece, size - at); });
            size_t got = 0;
            if (window.Take(at, out.data(), out.size(), got)) fromMemory++;
            else got = ReaderOf(card)(at, out.data(), out.size());
            reads++;
            same = same && got > 0 && Same(*card, at, out, got);
            bounded = bounded && window.HeldBytes() <= kWindow + kPiece;
            at += got;
        }
        Check(same, "every read is the file's bytes");
        Check(bounded, "the window never holds more than it was given");
        Check(fromMemory == reads, "with the window kept ahead every read comes from memory: " +
                                       std::to_string(fromMemory) + " of " + std::to_string(reads));
        const filmahead::Counts counts = window.Totals();
        Check(counts.takes == uint64_t(reads) && counts.fromMemory == uint64_t(fromMemory), "the counts say so");
        Check(counts.bytes <= size && counts.pieces == (size + kPiece - 1) / kPiece,
              "each piece is read from the card once: " + std::to_string(counts.pieces) + " pieces, " +
                  std::to_string(counts.bytes) + " bytes");
        Check(!counts.failed, "nothing failed");
    }

    // The film's first read comes before the window has anything; a jump
    // ahead is not in the window either. Both go to the card, and the window
    // follows.
    void Misses()
    {
        const auto card = MakeCard(8u << 20);
        card->delayMs = 20;
        constexpr uint32_t kPiece = 64u << 10;
        constexpr uint64_t kWindow = 1u << 20;
        filmahead::Window window(ReaderOf(card), card->file.size(), 44, kWindow, kPiece);
        std::vector<uint8_t> out(128u << 10);
        size_t got = 0;
        Check(!window.Take(44, out.data(), out.size(), got), "the first read finds nothing yet");
        card->delayMs = 0;
        WaitFor([&] { return window.HeldBytes() >= kWindow - kPiece; });
        const uint64_t jump = 5u << 20;
        Check(!window.Take(jump, out.data(), out.size(), got), "a jump ahead is not in the window");
        const uint64_t next = jump + out.size();
        Check(WaitFor([&] { return window.HeldBytes() >= kWindow - kPiece; }), "the window fills again there");
        Check(window.Take(next, out.data(), out.size(), got) && got == out.size() && Same(*card, next, out, got),
              "and the read after the jump comes from memory");
    }

    // The end of the file: what there is.
    void End()
    {
        const auto card = MakeCard((1u << 20) + 1000);
        const uint64_t size = card->file.size();
        filmahead::Window window(ReaderOf(card), size, 0, 4u << 20, 64u << 10);
        Check(WaitFor([&] { return window.HeldBytes() == size; }), "a small file is held whole");
        std::vector<uint8_t> out(128u << 10);
        const uint64_t at = size - 5000;
        size_t got = 0;
        Check(window.Take(at, out.data(), out.size(), got) && got == 5000 && Same(*card, at, out, got),
              "a read past the end gets the last 5000 bytes");
        Check(!window.Take(size, out.data(), out.size(), got) && got == 0, "a read at the end gets nothing");
    }

    // A card that answers short: no more reading ahead, no hang.
    void Short()
    {
        const auto card = MakeCard(4u << 20);
        card->shortFrom = 1u << 20;
        filmahead::Window window(ReaderOf(card), card->file.size(), 0, 2u << 20, 64u << 10);
        Check(WaitFor([&] { return window.Totals().failed; }), "a short answer stops the reading ahead");
        std::vector<uint8_t> out(128u << 10);
        size_t got = 0;
        Check(window.Take(0, out.data(), out.size(), got) && Same(*card, 0, out, got), "what was read stays good");
        Check(!window.Take(1u << 20, out.data(), out.size(), got), "and the rest goes to the card");
    }

    // Closed while its thread waits for the card.
    void Closed()
    {
        const auto card = MakeCard(4u << 20);
        card->delayMs = 50;
        {
            filmahead::Window window(ReaderOf(card), card->file.size(), 0, 2u << 20, 64u << 10);
            WaitFor([&] { return card->reads.load() > 0; });
        }
        // The thread finishes the read it is in and ends.
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const int after = card->reads.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        Check(card->reads.load() == after, "a closed window reads no more");
    }
}

int main()
{
    Setting();
    Sequential();
    Misses();
    End();
    Short();
    Closed();
    std::printf("film-ahead: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
