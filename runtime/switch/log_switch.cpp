// The log on the Switch (MW2_LOG_FILE; horizon::OpenLog, from main.cpp).
//
// Every line the runtime writes goes to stderr, from whichever thread logged
// it, and stderr is one FILE with one lock. Up to 7 Dec the lines gathered in
// 64 KB of stdio's buffer, and a thread of the log's wrote them to the card
// twice a second -- with stderr's lock held for the whole write, as stdio's
// flush does, and so did a thread whose line filled the buffer. While a level
// loads the card is the loader's, and such a write took up to half a second;
// every thread that logged a line meanwhile waited that long for the lock. The
// audio mixer logs from inside its callback (MW2_TRACE_MOVIES's line every
// sixteenth frame, audout running dry): in the second mission's loading film
// 77 of its 79 callbacks of 20 ms or more, up to 518 ms, waited in such a line
// for stderr's lock while this thread's write of 2 to 19 KB took 200 to 600 ms
// (MW2_MIXER_TRACE, NxMixerStall); the film's thread, which logs its steps,
// stood still with it.
//
// MW2_LOG_QUEUE (on unless 0): stderr is a device of this file's whose write
// copies the bytes into 1 MB of memory (log_queue.h) and returns, and a thread
// of the log's takes them from there and writes them to the file through a
// FILE of its own. stderr's lock is held for a copy, never for the card. A line
// that finds the memory full is left out and counted, and the count is written
// where it would have been, rather than the thread that logged it waiting for
// the card. At a fault and on every way out (LogDirect) what is held goes to
// the card at once; from then on a line goes behind it into the file's own
// buffer on the thread that writes it, and each LogDirect, and exit's own
// flushes, put that on the card. 0: the old way.
#include "horizon.h"
#include "../env.h"
#include "../log.h"
#include "../log_queue.h"
#include "../platform.h"

#include <switch.h>
#if !defined(MW2_SWITCH2)
#include <sys/iosupport.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#if !defined(MW2_SWITCH2)
namespace
{
    constexpr size_t kQueueBytes = size_t(1) << 20;
    // Written out once this much waits, as the old buffer was when it filled,
    // and twice a second in any case.
    constexpr size_t kWriteAt = size_t(64) << 10;
    constexpr auto kWriteEvery = std::chrono::milliseconds(500);
    constexpr auto kLook = std::chrono::milliseconds(50);

    alignas(64) char g_storage[kQueueBytes];
    mw2log::Queue g_queue(g_storage, sizeof g_storage);
    // stderr's own buffer: a line at a time into the queue.
    char g_lineBuffer[4096];

    FILE* g_file = nullptr;   // the log on the card: the writer's, and a direct write's
    // Held by whoever writes to g_file: the writer, or a direct write at a fault
    // or a way out (which may be the writer itself, faulting in the middle).
    RMutex g_writing;
    std::atomic<bool> g_direct{ false };

    // What the queue holds, into the file, and a line for what was left out;
    // to the card too, when `flush`.
    void WriteOut(bool flush)
    {
        rmutexLock(&g_writing);
        uint64_t writes = 0, bytes = 0;
        g_queue.Dropped(writes, bytes);
        if (g_queue.Held() || writes || flush)
        {
            const uint64_t began = horizon::MixerTraceIoBegin();
            const size_t wrote = g_queue.Take([](const char* data, size_t length) {
                std::fwrite(data, 1, length, g_file);
            });
            if (writes)
                std::fprintf(g_file, "%s[w] log: %llu lines (%llu KB) left out here: the card was behind by the %zu"
                             " KB the log holds\n", mw2log::Stamp(), (unsigned long long)writes,
                             (unsigned long long)(bytes >> 10), kQueueBytes >> 10);
            if (flush) std::fflush(g_file);
            horizon::MixerTraceIoEnd(began, wrote, horizon::kIoLogWrite);
        }
        rmutexUnlock(&g_writing);
    }

    // stderr's device. stdio calls it with stderr's lock held, so one line at
    // a time is put.
    ssize_t Write(struct _reent*, void*, const char* bytes, size_t length)
    {
        if (g_direct.load(std::memory_order_acquire))
        {
            // A fault or a way out has begun: behind what the queue held, into
            // the file's buffer, which the next LogDirect puts on the card.
            rmutexLock(&g_writing);
            WriteOut(false);
            std::fwrite(bytes, 1, length, g_file);
            rmutexUnlock(&g_writing);
            return ssize_t(length);
        }
        g_queue.Put(bytes, length);   // left out and counted when it does not fit
        return ssize_t(length);
    }

    int Open(struct _reent*, void*, const char*, int, int) { return 0; }
    int Close(struct _reent*, void*) { return 0; }

    devoptab_t g_device{};

    void Writer(void*)
    {
        platform::LowerThreadPriority();
        horizon::MixerTraceNameThread("log writer");
        auto last = std::chrono::steady_clock::now();
        for (;;)
        {
            std::this_thread::sleep_for(kLook);
            if (g_direct.load(std::memory_order_acquire)) return;
            const auto now = std::chrono::steady_clock::now();
            const size_t held = g_queue.Held();   // a line left out finds it full: held too
            if (!held || (held < kWriteAt && now - last < kWriteEvery)) continue;
            last = now;
            WriteOut(true);
        }
    }

    // The way it was: stdio's 64 KB, written by a thread of the log's under
    // the game's twice a second, or by the thread whose line fills them, with
    // stderr's lock held while the card takes them.
    bool OpenOldWay(const char* path, bool append)
    {
        if (!std::freopen(path, append ? "a" : "w", stderr)) return false;
        static char buffer[64 * 1024];
        std::setvbuf(stderr, buffer, _IOFBF, sizeof buffer);
        platform::StartThread([](void*) {
            platform::LowerThreadPriority();
            horizon::MixerTraceNameThread("log writer");
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                // How much the buffer held, read without its lock: for the
                // trace's line, never for the write.
                const uint64_t began = horizon::MixerTraceIoBegin();
                const size_t held = stderr->_p && stderr->_bf._base ? size_t(stderr->_p - stderr->_bf._base) : 0;
                std::fflush(stderr);
                horizon::MixerTraceIoEnd(began, held, horizon::kIoLogFlush);
            }
        }, nullptr, 64 * 1024, "log writer");
        return true;
    }
}

bool horizon::OpenLog(const char* path, bool append)
{
    const char* asked = env::Text("MW2_LOG_QUEUE");
    if (asked && asked[0] == '0' && !asked[1]) return OpenOldWay(path, append);
    g_file = std::fopen(path, append ? "a" : "w");
    if (!g_file) return false;
    std::setvbuf(g_file, nullptr, _IOFBF, size_t(64) << 10);
    rmutexInit(&g_writing);
    g_device.name = "mw2log";
    g_device.structSize = sizeof(int);
    g_device.open_r = Open;
    g_device.close_r = Close;
    g_device.write_r = Write;
    if (AddDevice(&g_device) < 0 || !std::freopen("mw2log:/", "w", stderr))
    {
        // Nothing of the queue's then: the file is the old way's.
        std::fclose(g_file);
        g_file = nullptr;
        return OpenOldWay(path, append);
    }
    std::setvbuf(stderr, g_lineBuffer, _IOLBF, sizeof g_lineBuffer);
    // exit() runs this before stdio's own flushes, which then put the rest on the card.
    std::atexit([] { horizon::LogDirect(); });
    if (!platform::StartThread(Writer, nullptr, 64 * 1024, "log writer"))
        LogDirect();   // no thread to write it out: every line into the file's own buffer
    return true;
}

void horizon::LogDirect()
{
    if (!g_file)
    {
        std::fflush(stderr);   // the old way: stdio's flush is the write
        return;
    }
    // From here on a line goes into the file's buffer behind what the queue
    // held (Write); this call, and exit's flushes, put that on the card.
    g_direct.store(true, std::memory_order_release);
    WriteOut(true);
}
#else
// The Switch 2's libounce: stdio's 64 KB, flushed twice a second, as before.
bool horizon::OpenLog(const char* path, bool append)
{
    if (!std::freopen(path, append ? "a" : "w", stderr)) return false;
    static char buffer[64 * 1024];
    std::setvbuf(stderr, buffer, _IOFBF, sizeof buffer);
    platform::StartThread([](void*) {
        platform::LowerThreadPriority();
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            std::fflush(stderr);
        }
    }, nullptr, 64 * 1024, "log writer");
    return true;
}

void horizon::LogDirect() { std::fflush(stderr); }
#endif
