// The log's queue between the threads that log and the one that writes the
// log out (runtime/log_queue.h, MW2_LOG_QUEUE on the Switch), checked on a PC:
//   * what is put comes out byte for byte and in order, across the ring's end;
//   * a put that does not fit in what is free is left out whole, counted with
//     its bytes, and the next one that fits goes in after the room comes back;
//     one that fills the ring exactly goes in, and one longer than the ring
//     never does;
//   * a take of at most so many bytes leaves the rest for the next;
//   * the room comes back only once the writer has the bytes: a put during a
//     take does not overwrite what the take is still reading;
//   * one thread putting lines and another taking them at once: every line
//     that comes out is whole and in order, and the lines out and the lines
//     left out add up to the lines put.
#include "log_queue.h"

#include <atomic>
#include <cstdio>
#include <cstring>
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

    std::string TakeAll(mw2log::Queue& queue, size_t most = SIZE_MAX)
    {
        std::string out;
        queue.Take([&](const char* data, size_t length) { out.append(data, length); }, most);
        return out;
    }

    void InOrder()
    {
        std::vector<char> storage(64);
        mw2log::Queue queue(storage.data(), storage.size());
        std::string put, got;
        uint64_t refused = 0, refusedBytes = 0;
        // Lines of 1 to 23 bytes, taken now and then, round the ring many times.
        for (int i = 0; i < 400; i++)
        {
            const std::string line = std::to_string(i) + std::string(size_t(i % 20), char('a' + i % 26)) + "\n";
            if (queue.Put(line.data(), line.size())) put += line;
            else
            {
                refused++;
                refusedBytes += line.size();
                got += TakeAll(queue);
                Check(queue.Put(line.data(), line.size()), "a line fits once the ring is empty");
                put += line;
            }
            if (i % 7 == 0) got += TakeAll(queue);
        }
        got += TakeAll(queue);
        Check(got == put, "what is put comes out byte for byte and in order, round the ring's end");
        Check(queue.Held() == 0, "nothing is held once all is taken");
        uint64_t writes = 0, bytes = 0;
        queue.Dropped(writes, bytes);
        Check(refused > 0, "the ring filled at times");
        Check(writes == refused && bytes == refusedBytes, "and each put it refused was counted with its bytes");
    }

    void Full()
    {
        std::vector<char> storage(32);
        mw2log::Queue queue(storage.data(), storage.size());
        const std::string twenty(20, 'x'), twelve(12, 'y'), one(1, 'z');
        Check(queue.Put(twenty.data(), twenty.size()), "20 of 32 bytes go in");
        Check(!queue.Put(twenty.data(), twenty.size()), "20 more do not fit in the 12 free");
        Check(queue.Held() == 20, "and nothing of them went in: the ring holds 20");
        Check(queue.Put(twelve.data(), twelve.size()), "12 fill it exactly");
        Check(!queue.Put(one.data(), one.size()), "a byte more does not fit");
        uint64_t writes = 0, bytes = 0;
        queue.Dropped(writes, bytes);
        Check(writes == 2 && bytes == 21, "the two left out are counted with their bytes");
        queue.Dropped(writes, bytes);
        Check(writes == 0 && bytes == 0, "the count is taken as it is read");
        Check(TakeAll(queue) == twenty + twelve, "what went in comes out");
        const std::string longer(33, 'w');
        Check(!queue.Put(longer.data(), longer.size()), "a put longer than the ring never fits");
        Check(queue.Put(one.data(), 0), "an empty put goes in");
        Check(queue.Held() == 0, "and holds nothing");
    }

    void Partial()
    {
        std::vector<char> storage(16);
        mw2log::Queue queue(storage.data(), storage.size());
        // Moved round so that the next put wraps.
        queue.Put("0123456789", 10);
        TakeAll(queue);
        queue.Put("abcdefghij", 10);   // 6 at the end, 4 at the start
        Check(TakeAll(queue, 3) == "abc", "a take of at most 3 bytes takes 3");
        Check(queue.Held() == 7, "and leaves 7");
        int pieces = 0;
        std::string rest;
        queue.Take([&](const char* data, size_t length) { pieces++; rest.append(data, length); });
        Check(rest == "defghij" && pieces == 2, "the rest comes in two pieces where the ring wraps");
    }

    // A put while the take is still reading: the room it frees comes back only
    // once the writer has returned.
    void RoomAfterWrite()
    {
        std::vector<char> storage(8);
        mw2log::Queue queue(storage.data(), storage.size());
        queue.Put("AAAAAAAA", 8);
        bool refused = false;
        std::string seen;
        queue.Take([&](const char* data, size_t length) {
            refused = !queue.Put("BBBB", 4);
            seen.assign(data, length);
        });
        Check(refused, "a put during the take finds no room yet");
        Check(seen == "AAAAAAAA", "and what the take reads is what was put");
        Check(queue.Put("BBBB", 4), "after the take the room is there");
    }

    void TwoThreads()
    {
        std::vector<char> storage(4096);
        mw2log::Queue queue(storage.data(), storage.size());
        constexpr int kLines = 200000;
        std::atomic<bool> done{ false };
        int putCount = 0;
        std::thread putter([&] {
            char line[64];
            for (int i = 0; i < kLines; i++)
            {
                const int length = std::snprintf(line, sizeof line, "line %d %s\n", i, i % 3 ? "abcdefgh" : "x");
                if (queue.Put(line, size_t(length))) putCount++;
            }
            done = true;
        });
        std::string carry;
        int lines = 0, last = -1, malformed = 0, outOfOrder = 0;
        const auto take = [&] {
            queue.Take([&](const char* data, size_t length) { carry.append(data, length); });
            size_t at = 0, end;
            while ((end = carry.find('\n', at)) != std::string::npos)
            {
                const std::string one = carry.substr(at, end - at);
                int n = -1;
                char word[16] = {};
                if (std::sscanf(one.c_str(), "line %d %15s", &n, word) != 2 ||
                    std::strcmp(word, n % 3 ? "abcdefgh" : "x") != 0)
                    malformed++;
                else if (n <= last)
                    outOfOrder++;
                else
                    last = n;
                lines++;
                at = end + 1;
            }
            carry.erase(0, at);
        };
        while (!done.load()) take();
        putter.join();
        take();
        uint64_t writes = 0, bytes = 0;
        queue.Dropped(writes, bytes);
        Check(malformed == 0, "every line taken while another thread puts is whole (" + std::to_string(malformed) +
                                  " were not)");
        Check(outOfOrder == 0, "and in order");
        Check(carry.empty(), "and none is left cut");
        Check(lines == putCount, "the lines out are the lines that went in");
        Check(uint64_t(lines) + writes == uint64_t(kLines), "and with those left out they are the lines put (" +
                                                                 std::to_string(lines) + " + " +
                                                                 std::to_string(writes) + ")");
    }
}

int main()
{
    InOrder();
    Full();
    Partial();
    RoomAfterWrite();
    TwoThreads();
    std::printf("log-queue: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
