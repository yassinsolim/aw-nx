// Which sixteens of a range's pages the write watch asks at once
// (runtime/gpu/watch_wide.h, MW2_WATCH_WIDE): the walk over a table of pages
// kept here, against the same range asked a page at a time. The answer has to
// be the same for every range and every written page, no sixteen may reach
// outside the range, and a range of sixteen pages or more with nothing written
// leaves no page to be asked alone. And the short ranges MW2_WATCH_SHORT asks.
#include "gpu/watch_wide.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
    namespace wide = gpu::watch::wide;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAIL: %s\n", what.c_str());
    }

    constexpr uint32_t kTable = 160;

    struct Asked
    {
        bool unwritten;      // the range's answer
        uint32_t sixteens;   // asked at once
        uint32_t alone;      // pages asked one at a time
        bool outside;        // a sixteen reached outside the range
    };

    // Unwritten as memory_watch.cpp has it: the walk, then a page at a time
    // from where the walk stopped.
    Asked Ask(const std::vector<uint8_t>& written, uint32_t first, uint32_t last)
    {
        Asked asked{ true, 0, 0, false };
        uint32_t q = wide::Walk(first, last, [&](uint32_t at) {
            asked.sixteens++;
            if (at < first || at + (wide::kPages - 1) > last) asked.outside = true;
            for (uint32_t k = 0; k < wide::kPages; k++)
                if (written[at + k]) return false;
            return true;
        });
        for (; q <= last; q++)
        {
            asked.alone++;
            if (written[q]) { asked.unwritten = false; break; }
        }
        return asked;
    }

    std::string Range(uint32_t first, uint32_t last)
    {
        return "pages " + std::to_string(first) + " to " + std::to_string(last);
    }
}

int main()
{
    for (uint32_t first = 0; first < 36; first++)
        for (uint32_t pages = 1; pages <= 70; pages++)
        {
            const uint32_t last = first + pages - 1;
            const std::string range = Range(first, last);

            // Nothing written.
            std::vector<uint8_t> written(kTable, 0);
            Asked asked = Ask(written, first, last);
            Check(asked.unwritten, range + ": unwritten when nothing is written");
            Check(!asked.outside, range + ": no sixteen reaches outside the range");
            if (pages < wide::kPages)
            {
                Check(asked.sixteens == 0 && asked.alone == pages,
                      range + ": fewer than sixteen pages are asked one at a time");
            }
            else
            {
                Check(asked.alone == 0, range + ": no page is asked alone");
                Check(asked.sixteens == (pages + wide::kPages - 1) / wide::kPages,
                      range + ": one sixteen for each sixteen pages and one for the rest");
            }

            // Written all round the range and not in it: still unwritten.
            std::fill(written.begin(), written.end(), uint8_t(1));
            std::fill(written.begin() + first, written.begin() + last + 1, uint8_t(0));
            asked = Ask(written, first, last);
            Check(asked.unwritten && !asked.outside,
                  range + ": pages written outside the range do not count");

            // Each page of the range written, alone: the range reads written,
            // and the page itself is one of those asked one at a time.
            for (uint32_t page = first; page <= last; page++)
            {
                std::fill(written.begin(), written.end(), uint8_t(0));
                written[page] = 1;
                asked = Ask(written, first, last);
                Check(!asked.unwritten,
                      range + ": written when page " + std::to_string(page) + " is");
                Check(!asked.outside && asked.alone >= 1,
                      range + ": page " + std::to_string(page) + " is met a page at a time");
            }
        }

    // The first and the last page written together: written, whichever the
    // walk meets first.
    std::vector<uint8_t> written(kTable, 0);
    written[3] = written[52] = 1;
    Check(!Ask(written, 3, 52).unwritten, "pages 3 to 52: written at both ends");

    // A short range (MW2_WATCH_SHORT): asked as memory_watch.cpp asks it, the
    // sixteen from its first page under its lanes, it answers for its own
    // pages and for none past them, and no sixteen runs off the table's end.
    for (uint32_t first = 0; first < kTable; first++)
        for (uint32_t pages = 1; pages <= 20 && first + pages <= kTable; pages++)
        {
            const uint32_t last = first + pages - 1;
            const bool can = pages >= 4 && pages <= 15 && first + 16 <= kTable;
            Check(wide::Short(first, last, kTable) == can, Range(first, last) + ": whether it is asked at once");
            if (!can) continue;
            const uint8_t* lanes = wide::Lanes(pages);
            for (uint32_t page = first; page < first + 16; page++)
            {
                std::vector<uint8_t> marked(kTable, 0);
                marked[page] = 255;
                bool met = false;
                for (uint32_t k = 0; k < wide::kPages; k++) met |= (marked[first + k] & lanes[k]) != 0;
                Check(met == (page <= last), Range(first, last) + ": page " + std::to_string(page) + " written");
            }
        }

    std::printf("watch-wide: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
