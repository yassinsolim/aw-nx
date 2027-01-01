// The recorder thread and the queue that feeds it. See recorder.h.
//
// One ring of bytes, one producer (the ring consumer) and one reader (the
// recorder). A call is a header and the call's copy of its arguments, placed
// at the end of the ring and made visible by moving `written` past it; the
// recorder makes it and moves `made` past it. A call that would run off the
// end of the ring starts again at the beginning, behind a header that says so.
//
// The recorder works in bursts. It sleeps while fewer than kWakeBytes are
// queued and none of it is due, and the consumer wakes it once that many are
// waiting, or at once for a call that has to reach the GPU (a submission, the
// frame's hand-off: Host), when a thread waits for the recorder (WaitMade), and
// when the consumer has had nothing to read for a while (Flush). A call is queued
// every two microseconds or so, and the recorder makes one faster than that,
// so a recorder that spun until the next one arrived never slept: it held a
// whole core spinning, which on a four-core machine is a core the consumer
// and the title's threads are short of. A wake is a system call, so it is not
// made per call either.
//
// Nor is a call published as it is queued. Moving `written` and looking at
// the recorder's sleep flag are two sequentially consistent accesses to lines
// the recorder reads, and done per call they were a seventh of the consumer's
// time for a recorder that only looks once a burst has gathered. So calls are
// published kPublishBytes at a time, and at once for a call that is due now.
// Everything that hands out a position or waits publishes first (Position,
// Flush, Drain, the wait for room in Reserve), so a position any thread holds
// is one the recorder can see and reach, and `urgent` never names a call it
// cannot see. Only the queuing thread publishes; Wake and WaitMade, which any
// thread may run, read `written` and never `reserved`.
#include "recorder.h"
#include "../../diagnostics.h"
#include "../../crash.h"
#include "../../env.h"
#include "../../log.h"
#include "../../hang_marks.h"
#include "../../platform.h"
#include "../../report.h"
#include "../../word_wait.h"

#include <atomic>
#include <thread>

// The spin hint: pause on x86, yield on arm64. Both tell the core that this
// loop is waiting for another one, which on a phone's shared cluster is the
// difference between a spin that costs a rival thread nothing and one that
// costs it a frame.
#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#define MW2_SPIN_HINT() _mm_pause()
#elif defined(__aarch64__) || defined(__arm__)
#define MW2_SPIN_HINT() __asm__ __volatile__("yield" ::: "memory")
#else
#define MW2_SPIN_HINT() ((void)0)
#endif

namespace vk::record::detail
{
    bool threaded = false;
    VkCommandBuffer into = VK_NULL_HANDLE;
    void (*settle)() = nullptr;
    void (*release)() = nullptr;
}

namespace
{
    using vk::record::detail::Header;

    // A frame queues about 2 MB; this is several frames.
    constexpr uint64_t kBytes = 16u << 20;
    // Pauses before the consumer sleeps waiting for the recorder: tens of
    // microseconds. The recorder does not spin.
    constexpr uint32_t kSpins = 4000;
    // Queued bytes that wake a sleeping recorder: a hundred or so draws.
    constexpr uint64_t kWakeBytes = 64u << 10;
    // Queued bytes that are published together: a dozen or so draws, some tens
    // of microseconds of the consumer's work. Large enough that the cost of
    // publishing is spread over many calls, and an eighth of kWakeBytes, so the
    // recorder's bursts start within an eighth of where they did; what is left
    // unpublished when the stream stops is published by Flush.
    constexpr uint64_t kPublishBytes = 8u << 10;

    // Each side's own fields on lines of their own, so neither side's writes
    // take the other's cache line away from it on every call.
    struct Queue
    {
        // The producer's.
        uint8_t* ring = nullptr;
        uint64_t reserved = 0;      // queued, not all of it published
        uint64_t published = 0;     // `written` as last stored
        uint64_t madeSeen = 0;      // `made` as last read, which only grows
        uint64_t wokenFrom = ~0ull; // the sleep (its sleptAt) already woken for gathered calls
        uint64_t roomWaits = 0;
        alignas(64) std::atomic<uint64_t> written{ 0 };
        // Calls up to here are due now: a submission among them, or a thread
        // waiting for them. Only moves forward.
        std::atomic<uint64_t> urgent{ 0 };
        std::atomic<uint32_t> wakes{ 0 };           // what a sleeping recorder waits on
        std::atomic<bool> recorderAsleep{ false };
        std::atomic<uint64_t> sleptAt{ 0 };         // `made` when it went to sleep
        alignas(64) std::atomic<uint64_t> made{ 0 };
        // The least position a thread sleeps for, ~0 for none, and the word it
        // sleeps on, which moves when `made` gets there.
        std::atomic<uint64_t> wanted{ ~0ull };
        std::atomic<uint32_t> reached{ 0 };
        std::atomic<uint64_t> waits{ 0 };           // any thread's
        // The recorder's.
        alignas(64) bool stopping = false;
        std::atomic<uint64_t> calls{ 0 }, sleeps{ 0 };
        std::thread thread;
    };
    Queue q;
    // Calls queued for one command buffer go into another: the recorder's
    // alone (vk::record::Redirect).
    VkCommandBuffer redirectFrom = VK_NULL_HANDLE, redirectTo = VK_NULL_HANDLE;

    void Run()
    {
        crash::RegisterThread("recorder");
        platform::SetThreadAffinity(platform::ThreadAffinityRole::PerformanceCore);
        uint8_t* const ring = q.ring;
        uint64_t at = q.made.load(std::memory_order_relaxed);
        uint64_t calls = 0;
        // Whether what is queued past `at` has to be made now.
        const auto due = [&](uint64_t end) {
            return end - at >= kWakeBytes || q.urgent.load(std::memory_order_seq_cst) > at;
        };
        while (!q.stopping)
        {
            const uint64_t end = q.written.load(std::memory_order_acquire);
            if (!due(end))
            {
                q.calls.store(calls, std::memory_order_relaxed);
                // Asleep before looking once more; the producer publishes before
                // it looks at this, so one of the two sees the other. It waits
                // on `wakes`, not on `written`: a wait on `written` spins first,
                // and returned at the next call queued.
                const uint32_t seen = q.wakes.load(std::memory_order_seq_cst);
                q.sleptAt.store(at, std::memory_order_relaxed);
                q.recorderAsleep.store(true, std::memory_order_seq_cst);
                if (!due(q.written.load(std::memory_order_seq_cst)))
                {
                    q.sleeps.fetch_add(1, std::memory_order_relaxed);
                    hang::Set(hang::kRecorder, "asleep");
                    word::Wait(q.wakes, seen);
                }
                q.recorderAsleep.store(false, std::memory_order_relaxed);
                continue;
            }
            hang::Set(hang::kRecorder, "making calls");
            while (at != end)
            {
                Header* header = reinterpret_cast<Header*>(ring + (at & (kBytes - 1)));
                if (header->run)
                {
                    if (!header->joins && vk::record::detail::settle) vk::record::detail::settle();
                    header->run(header + 1,
                                header->command == redirectFrom ? redirectTo : header->command);
                }
                at += header->bytes;
                calls++;
                q.made.store(at, std::memory_order_seq_cst);
                // Only the call a thread sleeps for wakes it, not each one
                // before it. One that asks after the exchange saw `made`, or
                // sees `reached` moved and asks again (WaitMade).
                if (at >= q.wanted.load(std::memory_order_seq_cst))
                {
                    q.wanted.store(~0ull, std::memory_order_seq_cst);
                    q.reached.fetch_add(1, std::memory_order_seq_cst);
                    word::WakeAll(q.reached);
                }
            }
        }
        q.calls.store(calls, std::memory_order_relaxed);
    }

    void RaiseUrgent(uint64_t to)
    {
        uint64_t was = q.urgent.load(std::memory_order_relaxed);
        while (was < to && !q.urgent.compare_exchange_weak(was, to, std::memory_order_seq_cst)) {}
    }

    void Ring()
    {
        q.wakes.fetch_add(1, std::memory_order_seq_cst);
        word::WakeOne(q.wakes);
    }

    // Everything published so far is due now, and a sleeping recorder is woken
    // for it. Any thread.
    void Wake()
    {
        RaiseUrgent(q.written.load(std::memory_order_seq_cst));
        if (q.recorderAsleep.load(std::memory_order_seq_cst)) Ring();
    }

    // Publishes everything queued, and wakes a sleeping recorder if that is
    // enough for a burst or `now` says it is due. The queuing thread only.
    void PublishAll(bool now)
    {
        // Published before the sleep flag is looked at, both sequentially
        // consistent: the recorder sets its flag before it looks at `written`
        // once more, so one of the two sees the other.
        q.published = q.reserved;
        q.written.store(q.reserved, std::memory_order_seq_cst);
        if (now) RaiseUrgent(q.reserved);
        if (!q.recorderAsleep.load(std::memory_order_seq_cst)) return;
        const uint64_t slept = q.sleptAt.load(std::memory_order_relaxed);
        if (now || (q.reserved - slept >= kWakeBytes && q.wokenFrom != slept))
        {
            // Until it clears its flag the recorder still looks asleep: one wake
            // a sleep is enough.
            q.wokenFrom = slept;
            Ring();
        }
    }

    void WaitMade(uint64_t position)
    {
        if (q.made.load(std::memory_order_acquire) >= position) return;
        hang::At at(hang::kConsumer, "waiting for the recorder");
        Wake();
        for (uint32_t i = 0; i < kSpins; i++)
        {
            MW2_SPIN_HINT();
            if (q.made.load(std::memory_order_acquire) >= position) return;
        }
        for (;;)
        {
            // `reached` before asking, and `made` after: the recorder moves
            // `made` before it looks at what is asked for, so it sees this or
            // this sees it; and where it takes back what another thread asked
            // for and this with it, `reached` has moved and the wait returns.
            const uint32_t seen = q.reached.load(std::memory_order_seq_cst);
            uint64_t least = q.wanted.load(std::memory_order_seq_cst);
            while (position < least &&
                   !q.wanted.compare_exchange_weak(least, position, std::memory_order_seq_cst)) {}
            if (q.made.load(std::memory_order_seq_cst) >= position) return;
            word::Wait(q.reached, seen);
        }
    }
}

void* vk::record::detail::Reserve(uint32_t bytes)
{
    uint64_t at = q.reserved;
    uint64_t offset = at & (kBytes - 1);
    const uint64_t pad = offset + bytes > kBytes ? kBytes - offset : 0;
    const uint64_t end = at + pad + bytes;
    if (end - q.madeSeen > kBytes)
    {
        q.madeSeen = q.made.load(std::memory_order_acquire);
        if (end - q.madeSeen > kBytes)
        {
            q.roomWaits++;
            report::Timed spent(report::kRecorderWait);
            // The room may be behind calls not published yet, which the
            // recorder would never reach.
            if (release) release();
            PublishAll(false);
            WaitMade(end - kBytes);
            q.madeSeen = q.made.load(std::memory_order_acquire);
        }
    }
    if (pad)
    {
        new (q.ring + offset) Header{ nullptr, VK_NULL_HANDLE, uint32_t(pad), 0 };
        at += pad;
        offset = 0;
    }
    q.reserved = at + bytes;
    return q.ring + offset;
}

void vk::record::detail::Publish(bool now)
{
    // The producer's own fields only, on all but one call in some dozens.
    if (!now && q.reserved - q.published < kPublishBytes) return;
    PublishAll(now);
}

void vk::record::Flush()
{
    if (detail::threaded) PublishAll(true);
}

void vk::record::Start(void (*settle)())
{
    detail::settle = settle;
    if (detail::threaded) return;
    static const bool off =
        diag::kOn && diag::Text("MW2_RECORD_THREAD") && !diag::Flag("MW2_RECORD_THREAD");
    if (off)
    {
        LOGI("recorder: MW2_RECORD_THREAD=0, the consumer records its own commands");
        return;
    }
    q.ring = static_cast<uint8_t*>(::operator new(kBytes, std::align_val_t(64)));
    q.reserved = q.published = q.madeSeen = 0;
    q.written.store(0);
    q.made.store(0);
    q.urgent.store(0);
    q.sleptAt.store(0);
    q.wanted.store(~0ull);
    q.wokenFrom = ~0ull;
    q.stopping = false;
    detail::threaded = true;
    q.thread = std::thread(Run);
}

void vk::record::Stop()
{
    if (!detail::threaded) return;
    // The join below is a wait for the recorder like any other.
    if (detail::release) detail::release();
    Host([] { q.stopping = true; });
    q.thread.join();
    detail::threaded = false;
    ::operator delete(q.ring, std::align_val_t(64));
    q.ring = nullptr;
}

bool vk::record::Threaded() { return detail::threaded; }

void vk::record::Into(VkCommandBuffer command) { detail::into = command; }

uint64_t vk::record::Position()
{
    if (!detail::threaded) return 0;
    // Published first: a position is waited for, perhaps by another thread,
    // and the recorder only reaches what it can see.
    PublishAll(false);
    return q.reserved;
}

bool vk::record::Done(uint64_t position)
{
    return !detail::threaded || q.made.load(std::memory_order_acquire) >= position;
}

void vk::record::WaitFor(uint64_t position)
{
    if (Done(position)) return;
    if (detail::release) detail::release();
    q.waits.fetch_add(1, std::memory_order_relaxed);
    report::Timed spent(report::kRecorderWait);
    WaitMade(position);
}

void vk::record::Redirect(VkCommandBuffer from, VkCommandBuffer to)
{
    redirectFrom = from;
    redirectTo = to;
}

void vk::record::BeforeWaiting(void (*release)()) { detail::release = release; }

void vk::record::Drain() { WaitFor(Position()); }

void vk::record::Report()
{
    const uint64_t calls = q.calls.load();
    if (!calls) return;
    LOGI("recorder: %llu calls made on its own thread; it slept %llu times; the consumer"
         " waited for it %llu times, %llu of them for room in the queue",
         (unsigned long long)calls, (unsigned long long)q.sleeps.load(),
         (unsigned long long)(q.waits.load() + q.roomWaits), (unsigned long long)q.roomWaits);
}
