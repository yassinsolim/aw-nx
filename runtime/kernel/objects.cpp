#include "objects.h"
#include "kernel.h"
#include "../env.h"
#include "../guest.h"
#include "../log.h"
#include "../crash.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <map>
#include <thread>
#include <unordered_map>

#ifdef MW2_SWITCH
// Not <switch.h>: its Event and Semaphore would collide with the kernel's.
extern "C" {
#include <switch/types.h>
#include <switch/kernel/svc.h>
#include <switch/kernel/mutex.h>
}
#include "../switch/horizon.h"
#endif

namespace kernel
{
    // One per waiting thread, registered with every object it waits on.
    struct WaitBlock
    {
#ifdef MW2_SWITCH
        // Set under the dispatcher lock by whatever wakes the thread, which
        // sleeps on its address: a condition variable there would take back
        // Horizon's mutex on waking, and the lock is not one.
        std::atomic<int32_t> woken{ 0 };
        void Notify()
        {
            woken.store(1, std::memory_order_release);
            svcSignalToAddress(&woken, SignalType_Signal, 0, 1);
        }
#else
        std::condition_variable wake;
        void Notify() { wake.notify_one(); }
#endif
        // The event that was pulsed while this thread waited on it: the wait
        // is over though the event is not left set (Event::Pulse).
        const Dispatcher* pulsed = nullptr;
    };
}

using namespace kernel;

namespace
{
    using Clock = std::chrono::steady_clock;

    DispatcherMutex g_dispatcher;

    // Sleeps for the dispatcher lock and in waits (LockSleptNanoseconds).
    thread_local uint64_t t_lockSleptNs = 0, t_waitSleptNs = 0, t_otherSleptNs = 0;
    std::atomic<uint64_t> g_lockSleeps{ 0 }, g_lockSleptNs{ 0 };

    [[maybe_unused]] uint64_t SinceNs(Clock::time_point from)
    {
        return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - from).count());
    }

    [[maybe_unused]] void NoteLockSleep(uint64_t ns)
    {
        t_lockSleptNs += ns;
        g_lockSleeps.fetch_add(1, std::memory_order_relaxed);
        g_lockSleptNs.fetch_add(ns, std::memory_order_relaxed);
    }

    std::mutex g_handleLock;
    std::unordered_map<uint32_t, std::shared_ptr<Object>> g_handles;
    uint32_t g_nextHandle = 0x00010004;

    // X_DISPATCHER_HEADER: the type byte at +0, the signal state at +4 and the
    // wait list at +8 (flink) and +12 (blink); a semaphore's limit follows at
    // +16. A header naming one of the objects below holds its id in the flink
    // and this in the blink -- which the title's own initialisation, pointing
    // the list at itself, overwrites.
    constexpr uint32_t kSignature = 0x4D573200;   // 'MW2\0'
    enum : uint8_t
    {
        kNotificationEvent = 0, kSynchronizationEvent = 1, kMutantType = 2,
        kSemaphoreType = 5, kThreadType = 6, kNotificationTimer = 8, kSynchronizationTimer = 9,
    };

    std::mutex g_headerLock;
    std::unordered_map<uint32_t, std::shared_ptr<Object>> g_byHeader;   // by id
    uint32_t g_nextId = 1;

    // NT's timeout as a host deadline: negative is relative, positive an
    // absolute system time. False when it never falls due.
    bool DeadlineFor(const int64_t* timeout100ns, Clock::time_point& deadline)
    {
        if (!timeout100ns || *timeout100ns == INT64_MIN) return false;
        const int64_t value = *timeout100ns;
        int64_t relative = value < 0 ? -value
                                     : value - int64_t(SystemTime100ns());
        // A year is as good as for ever, and keeps the arithmetic in range.
        constexpr int64_t kYear = 365LL * 24 * 3600 * 10'000'000;
        relative = std::clamp<int64_t>(relative, 0, kYear);
        deadline = Clock::now() + std::chrono::nanoseconds(relative * 100);
        return true;
    }

    std::shared_ptr<Object> TakeUp(uint32_t address)
    {
        const uint8_t type = *GuestPtr<uint8_t>(address);
        const int32_t state = int32_t(uint32_t(*GuestPtr<be32>(address + 4)));
        switch (type)
        {
        case kNotificationEvent:
        case kSynchronizationEvent:
        {
            auto event = std::make_shared<Event>();
            event->manualReset = type == kNotificationEvent;
            event->signalled = state != 0;
            return event;
        }
        case kSemaphoreType:
        {
            auto semaphore = std::make_shared<Semaphore>();
            semaphore->count = state;
            semaphore->limit = int32_t(uint32_t(*GuestPtr<be32>(address + 16)));
            return semaphore;
        }
        // Signal state 1 is free; a mutant initialised owned is not taken up
        // here, since the header does not say by which of our threads.
        case kMutantType:
            return std::make_shared<Mutant>();
        case kNotificationTimer:
        case kSynchronizationTimer:
        {
            auto timer = std::make_shared<Timer>();
            timer->manualReset = type == kNotificationTimer;
            timer->signalled = state != 0;
            return timer;
        }
        default:
            return nullptr;
        }
    }

    void AttachLocked(const std::shared_ptr<Object>& object, uint32_t address)
    {
        const uint32_t id = g_nextId++;
        *GuestPtr<be32>(address + 8) = id;
        *GuestPtr<be32>(address + 12) = kSignature;
        object->guestHeader = address;
        g_byHeader[id] = object;
    }

    uint8_t TypeOf(const Object& object)
    {
        if (auto* timer = dynamic_cast<const Timer*>(&object))
            return timer->manualReset ? kNotificationTimer : kSynchronizationTimer;
        if (auto* event = dynamic_cast<const Event*>(&object))
            return event->manualReset ? kNotificationEvent : kSynchronizationEvent;
        if (dynamic_cast<const Semaphore*>(&object)) return kSemaphoreType;
        if (dynamic_cast<const Mutant*>(&object)) return kMutantType;
        return kThreadType;   // threads, and anything else a handle names
    }

    // Timers fall due on a thread of their own.
    struct TimerQueue
    {
        std::mutex lock;
        std::condition_variable wake;
        struct Entry { std::weak_ptr<Timer> timer; uint64_t generation; uint32_t periodMs; };
        std::multimap<Clock::time_point, Entry> due;
        bool started = false;

        void Run()
        {
            std::unique_lock held(lock);
            for (;;)
            {
                if (due.empty()) { wake.wait(held); continue; }
                const auto first = due.begin();
                if (Clock::now() < first->first) { wake.wait_until(held, first->first); continue; }
                const Clock::time_point when = first->first;
                const Entry entry = first->second;
                due.erase(first);
                held.unlock();
                bool again = false;
                if (auto timer = entry.timer.lock())
                {
                    std::lock_guard dispatch(g_dispatcher);
                    if (timer->generation == entry.generation)
                    {
                        timer->signalled = true;
                        timer->Wake();
                        again = entry.periodMs != 0;
                        timer->running = again;
                    }
                }
                held.lock();
                if (again)
                    due.emplace(when + std::chrono::milliseconds(entry.periodMs), entry);
            }
        }

        void Add(const std::shared_ptr<Timer>& timer, Clock::time_point when,
                 uint64_t generation, uint32_t periodMs)
        {
            std::lock_guard held(lock);
            if (!started)
            {
                started = true;
                std::thread([this] { Run(); }).detach();
            }
            due.emplace(when, Entry{ timer, generation, periodMs });
            wake.notify_one();
        }
    };
    // Leaked on purpose: the timer thread is detached and still reads the queue
    // while static destructors run at exit.
    TimerQueue& g_timers = *new TimerQueue;
}

uintptr_t kernel::CurrentThread()
{
    static thread_local char token;
    return uintptr_t(&token);
}

DispatcherMutex& kernel::DispatcherLock() { return g_dispatcher; }

#ifdef MW2_SWITCH
namespace
{
    // What it guards is a few loads and stores and at most a wake, so the
    // holder is usually done before a thread would be asleep.
    int DispatchSpins()
    {
        static const int spins = int(env::Number("MW2_DISPATCH_SPINS", 2000));
        return spins;
    }
}

bool kernel::DispatcherMutex::InheritsAsked()
{
    const bool on = env::Flag("MW2_DISPATCH_INHERIT");
    if (on)
        LOGI("kernel: MW2_DISPATCH_INHERIT=1: a thread that sleeps for the dispatcher lock runs its holder at its own "
             "priority until it is let go (Horizon's arbitrated lock)");
    return on;
}

void kernel::DispatcherMutex::LockSlow()
{
    for (int i = 0, spins = DispatchSpins(); i < spins; i++)
    {
        __asm__ volatile("yield");
        uint32_t free = 0;
        if (word_.load(std::memory_order_relaxed) == 0 &&
            word_.compare_exchange_weak(free, 1, std::memory_order_acquire))
            return;
    }
    // Held as 2 from here: its unlock wakes one sleeper, which takes it only if
    // nobody has in between.
    if (word_.exchange(2, std::memory_order_acquire) == 0) return;
    const Clock::time_point slept = Clock::now();
    {
        const horizon::MixerStep sleeping(horizon::MixerStepId::kLockSleep);
        do svcWaitForAddress(&word_, ArbitrationType_WaitIfEqual, 2, -1);
        while (word_.exchange(2, std::memory_order_acquire) != 0);
    }
    NoteLockSleep(SinceNs(slept));
}

void kernel::DispatcherMutex::WakeOne() { svcSignalToAddress(&word_, SignalType_Signal, 0, 1); }

// libnx's Mutex on the same word: the holder's handle, and the kernel's waiter
// bit while a thread sleeps for it (svcArbitrateLock, which runs the holder at
// the waiter's priority until svcArbitrateUnlock).
void kernel::DispatcherMutex::LockInheriting()
{
    Mutex* const m = reinterpret_cast<Mutex*>(&word_);
    if (mutexTryLock(m)) return;
    for (int i = 0, spins = DispatchSpins(); i < spins; i++)
    {
        __asm__ volatile("yield");
        if (word_.load(std::memory_order_relaxed) == 0 && mutexTryLock(m)) return;
    }
    const Clock::time_point slept = Clock::now();
    mutexLock(m);
    NoteLockSleep(SinceNs(slept));
}

bool kernel::DispatcherMutex::TryInheriting() { return mutexTryLock(reinterpret_cast<Mutex*>(&word_)); }

void kernel::DispatcherMutex::UnlockInheriting() { mutexUnlock(reinterpret_cast<Mutex*>(&word_)); }
#endif

uint64_t kernel::LockSleptNanoseconds() { return t_lockSleptNs; }
uint64_t kernel::WaitSleptNanoseconds() { return t_waitSleptNs; }
uint64_t kernel::OtherSleptNanoseconds() { return t_otherSleptNs; }
void kernel::NoteOtherSleep(uint64_t nanoseconds) { t_otherSleptNs += nanoseconds; }

void kernel::LockSleeps(uint64_t& count, uint64_t& nanoseconds)
{
    count = g_lockSleeps.load(std::memory_order_relaxed);
    nanoseconds = g_lockSleptNs.load(std::memory_order_relaxed);
}

void kernel::Dispatcher::Wake()
{
    for (WaitBlock* waiter : waiters) waiter->Notify();
}

namespace
{
    // The wait report's bookkeeping: a plain load and store rather than an
    // atomic increment, so a set racing another may go uncounted.
    void NoteSignal(Object& object, std::atomic<uint32_t>& counter, const char* thread, uint32_t lr)
    {
        counter.store(counter.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        object.lastSignalerThread.store(thread ? thread : crash::CurrentThreadName(),
                                        std::memory_order_relaxed);
        object.lastSignalerLr.store(lr, std::memory_order_relaxed);
    }
}

void kernel::Event::Satisfy(uintptr_t)
{
    if (!manualReset)
    {
        signalled = false;
        if (guestHeader) *GuestPtr<be32>(guestHeader + 4) = 0;
    }
}

// An auto-reset event may be taken by a wait that does not hold the lock
// (AcquireUnlocked), so even under it the reset is a compare-and-swap.
bool kernel::Event::Acquire(uintptr_t)
{
    if (manualReset) return signalled.load();
    bool expected = true;
    if (!signalled.compare_exchange_strong(expected, false)) return false;
    if (guestHeader) *GuestPtr<be32>(guestHeader + 4) = 0;
    return true;
}

void kernel::Event::Unsatisfy(uintptr_t)
{
    if (manualReset) return;
    signalled = true;
    if (guestHeader) *GuestPtr<be32>(guestHeader + 4) = 1;
}

// Only for an event whose state is not mirrored in a guest header, which the
// title may read itself and which only the lock keeps in step.
int kernel::Event::AcquireUnlocked(uintptr_t thread)
{
    if (guestHeader) return -1;
    return Acquire(thread) ? 1 : 0;
}

// Without the lock unless someone may be asleep on the event. A waiter counts
// itself in `waiting` before it looks at the state a last time and sleeps, and
// both that and the exchange here are sequentially consistent: either the
// waiter sees the event set, or this sees the waiter and wakes it under the lock.
// Setting an event already set wakes nobody: whoever waited when it was set
// was woken by that set, and whoever came since saw it set.
bool kernel::Event::Set(const char* thread, uint32_t lr)
{
    NoteSignal(*this, setCounter, thread, lr);
    if (!guestHeader)
    {
        const bool was = signalled.exchange(true);
        if (was || waiting.load() == 0) return was;
        std::lock_guard held(g_dispatcher);
        Wake();
        return was;
    }
    std::lock_guard held(g_dispatcher);
    const bool was = signalled.exchange(true);
    *GuestPtr<be32>(guestHeader + 4) = 1;
    Wake();
    return was;
}

bool kernel::Event::Pulse(const char* thread, uint32_t lr)
{
    std::lock_guard held(g_dispatcher);
    const bool was = signalled;
    signalled = false;
    setCounter++;
    resetCounter++;
    lastSignalerThread = thread ? thread : crash::CurrentThreadName();
    lastSignalerLr = lr;
    if (guestHeader) *GuestPtr<be32>(guestHeader + 4) = 0;
    // Every thread waiting now is let go, or the first of them for an event
    // that resets itself; one that waits later finds the event not set.
    for (WaitBlock* waiter : waiters)
    {
        if (waiter->pulsed) continue;
        waiter->pulsed = this;
        waiter->Notify();
        if (!manualReset) break;
    }
    return was;
}

bool kernel::Event::Reset(const char* thread, uint32_t lr)
{
    NoteSignal(*this, resetCounter, thread, lr);
    if (!guestHeader)
    {
        // Clearing an event that is clear, as a job loop does every pass,
        // writes nothing to a line every other thread reads.
        if (!signalled.load(std::memory_order_acquire)) return false;
        return signalled.exchange(false);
    }
    std::lock_guard held(g_dispatcher);
    const bool was = signalled.exchange(false);
    *GuestPtr<be32>(guestHeader + 4) = 0;
    return was;
}

int32_t kernel::Semaphore::Release(int32_t delta, bool* limitExceeded)
{
    std::lock_guard held(g_dispatcher);
    const int32_t previous = count;
    const int64_t next = int64_t(count) + delta;
    const bool exceeded = next > limit;
    if (limitExceeded) *limitExceeded = exceeded;
    if (exceeded)
    {
        // NT's NtReleaseSemaphore fails atomically when the limit would be
        // exceeded. The older KeReleaseSemaphore path retains its historical
        // saturating behavior when it does not request the status.
        if (limitExceeded) return previous;
        count = limit;
    }
    else
    {
        count = int32_t(next);
    }
    Wake();
    return previous;
}

int32_t kernel::Mutant::Release()
{
    std::lock_guard held(g_dispatcher);
    const int32_t previous = int32_t(depth);
    if (owner == CurrentThread() && depth && --depth == 0)
    {
        owner = 0;
        Wake();
    }
    return previous;
}

uint32_t kernel::Wait(Dispatcher* const* objects, uint32_t count, bool all,
                      const int64_t* timeout100ns)
{
    const uintptr_t me = CurrentThread();
    if (count == 1)
    {
        const int taken = objects[0]->AcquireUnlocked(me);
        if (taken == 1) return 0;   // STATUS_WAIT_0
        if (taken == 0 && timeout100ns && *timeout100ns == 0) return X_STATUS_TIMEOUT;
    }

    Clock::time_point deadline;
    const bool timed = DeadlineFor(timeout100ns, deadline);
    WaitBlock block;
    bool registered = false;
    uint32_t result = X_STATUS_TIMEOUT;

    std::unique_lock held(g_dispatcher);
    for (;;)
    {
        if (all)
        {
            bool ready = true;
            for (uint32_t i = 0; i < count && ready; i++) ready = objects[i]->Signalled(me);
            if (ready)
            {
                // An auto-reset event can still be taken from under us by a
                // wait without the lock; then give back what was taken and
                // look again. An object named twice is taken once.
                const auto repeated = [&](uint32_t n) {
                    for (uint32_t j = 0; j < n; j++)
                        if (objects[j] == objects[n]) return true;
                    return false;
                };
                uint32_t taken = 0;
                while (taken < count && (repeated(taken) || objects[taken]->Acquire(me))) taken++;
                if (taken == count)
                {
                    result = X_STATUS_SUCCESS;
                    break;
                }
                while (taken--)
                {
                    if (repeated(taken)) continue;
                    objects[taken]->Unsatisfy(me);
                    objects[taken]->Wake();
                }
                continue;
            }
        }
        else
        {
            uint32_t i = 0;
            while (i < count && !objects[i]->Acquire(me)) i++;
            if (i < count)
            {
                result = i;   // STATUS_WAIT_0 + i
                break;
            }
            // A pulse ends the wait for one of several objects as a set
            // would, and leaves nothing to take.
            if (block.pulsed)
            {
                i = 0;
                while (i < count && objects[i] != block.pulsed) i++;
                if (i < count) { result = i; break; }
            }
        }
        if (timed && Clock::now() >= deadline) break;
        if (!registered)
        {
            for (uint32_t i = 0; i < count; i++)
            {
                objects[i]->waiters.push_back(&block);
                objects[i]->waiting.fetch_add(1);
            }
            registered = true;
            // Look once more now that a set without the lock will see us.
            continue;
        }
#ifdef MW2_SWITCH
        // Every wake happens under the lock, so none is missed between the
        // look above and the sleep: one after the unlock leaves `woken` 1.
        block.woken.store(0, std::memory_order_relaxed);
        held.unlock();
        const int64_t ns = timed ? std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                            deadline - Clock::now()).count())
                                 : -1;
        const Clock::time_point slept = Clock::now();
        horizon::CoreTraceMark();
        {
            const horizon::MixerStep sleeping(horizon::MixerStepId::kWaitSleep);
            svcWaitForAddress(&block.woken, ArbitrationType_WaitIfEqual, 0, ns);
        }
        t_waitSleptNs += SinceNs(slept);
        held.lock();
#else
        if (timed) block.wake.wait_until(held, deadline);
        else block.wake.wait(held);
#endif
    }
    if (registered)
        for (uint32_t i = 0; i < count; i++)
        {
            auto& list = objects[i]->waiters;
            list.erase(std::find(list.begin(), list.end(), &block));
            objects[i]->waiting.fetch_sub(1, std::memory_order_relaxed);
        }
    return result;
}

uint32_t kernel::InsertHandle(std::shared_ptr<Object> object, const char* creatorThread, uint32_t creatorLr)
{
    std::lock_guard held(g_handleLock);
    const uint32_t handle = g_nextHandle;
    g_nextHandle += 4;
    if (!object->handle) object->handle = handle;
    if (!object->creatorThread)
        object->creatorThread = creatorThread ? creatorThread : crash::CurrentThreadName();
    if (!object->creatorLr)
        object->creatorLr = creatorLr;
    g_handles.emplace(handle, std::move(object));
    return handle;
}

std::shared_ptr<Object> kernel::LookupHandle(uint32_t handle)
{
    std::lock_guard held(g_handleLock);
    auto it = g_handles.find(handle);
    return it == g_handles.end() ? nullptr : it->second;
}

namespace
{
    // Bumped by every close, which forgets what each thread remembers. Handles
    // are never reused, so a remembered one is right until then.
    std::atomic<uint32_t> g_handleGeneration{ 0 };

    struct RememberedHandle
    {
        uint32_t handle = 0;
        uint32_t generation = 0;
        std::shared_ptr<Object> object;
    };
    constexpr uint32_t kRemembered = 16;
    // Never freed: a thread_local with a destructor needs thread-exit hooks
    // not every libc here has, and a thread's sixteen entries are small.
    thread_local RememberedHandle* t_remembered = nullptr;

    // Only what holds nothing but its state: a file or a thread kept alive
    // past its close would keep a host resource with it.
    bool Rememberable(const Object& object)
    {
        return dynamic_cast<const Event*>(&object) || dynamic_cast<const Semaphore*>(&object)
            || dynamic_cast<const Mutant*>(&object);
    }
}

Object* kernel::LookupHandleFast(uint32_t handle, std::shared_ptr<Object>& hold)
{
    if (!t_remembered) t_remembered = new RememberedHandle[kRemembered];
    RememberedHandle& slot = t_remembered[(handle >> 2) % kRemembered];
    const uint32_t generation = g_handleGeneration.load(std::memory_order_acquire);
    if (slot.handle == handle && slot.generation == generation && slot.object)
        return slot.object.get();
    std::shared_ptr<Object> object = LookupHandle(handle);
    if (!object) return nullptr;
    Object* raw = object.get();
    if (Rememberable(*raw))
    {
        slot.handle = handle;
        slot.generation = generation;
        slot.object = std::move(object);
    }
    else
    {
        hold = std::move(object);
    }
    return raw;
}

// The object goes with the last of its references, and its going can take a
// while: a file's is the card's close, which waits behind whatever else the
// card is serving -- 60 to 130 ms as a film ends while the level's shaders and
// textures are read. Let go with the table's lock held, it held up every
// other thread's lookup that long, the title's sound thread among them, which
// the mixer waits for: the sound broke each time a film closed (MW2_MIXER_TRACE,
// 9 Dec). So the handle is taken out under the lock and the object let go
// after it, still before the close returns.
bool kernel::CloseHandle(uint32_t handle)
{
    std::shared_ptr<Object> going;
    {
        std::lock_guard held(g_handleLock);
        const auto found = g_handles.find(handle);
        if (found == g_handles.end()) return false;
        going = std::move(found->second);
        g_handles.erase(found);
        g_handleGeneration.fetch_add(1, std::memory_order_acq_rel);
    }
    return true;
}

std::shared_ptr<Dispatcher> kernel::ObjectAt(uint32_t guestAddress)
{
    if (!guestAddress) return nullptr;
#ifdef MW2_SWITCH
    {
        const horizon::MixerStep locking(horizon::MixerStepId::kHeaderLock);
        g_headerLock.lock();
    }
    std::lock_guard held(g_headerLock, std::adopt_lock);
#else
    std::lock_guard held(g_headerLock);
#endif
    if (uint32_t(*GuestPtr<be32>(guestAddress + 12)) == kSignature)
    {
        auto it = g_byHeader.find(*GuestPtr<be32>(guestAddress + 8));
        if (it != g_byHeader.end()) return std::dynamic_pointer_cast<Dispatcher>(it->second);
    }
    auto object = TakeUp(guestAddress);
    if (!object) return nullptr;
    AttachLocked(object, guestAddress);
    return std::dynamic_pointer_cast<Dispatcher>(object);
}

void kernel::AttachHeader(const std::shared_ptr<Object>& object, uint32_t guestAddress,
                          uint8_t type)
{
    std::lock_guard held(g_headerLock);
    *GuestPtr<uint8_t>(guestAddress) = type;
    AttachLocked(object, guestAddress);
}

uint32_t kernel::HeaderOf(const std::shared_ptr<Object>& object)
{
    if (!object) return 0;
    {
        std::lock_guard held(g_headerLock);
        if (object->guestHeader) return object->guestHeader;
    }
    constexpr uint32_t kHeaderBytes = 32;
    const uint32_t address = AllocateGuest(kHeaderBytes);
    if (!address) return 0;
    std::memset(guest::Base() + guest::Fold(address), 0, kHeaderBytes);
    AttachHeader(object, address, TypeOf(*object));
    return address;
}

bool kernel::SetTimer(const std::shared_ptr<Timer>& timer, int64_t due100ns, uint32_t periodMs)
{
    Clock::time_point when;
    const int64_t due = due100ns;
    if (!DeadlineFor(&due, when)) when = Clock::now();
    uint64_t generation;
    bool was;
    {
        std::lock_guard held(g_dispatcher);
        was = timer->running;
        timer->running = true;
        timer->signalled = false;
        generation = ++timer->generation;
    }
    g_timers.Add(timer, when, generation, periodMs);
    return was;
}

bool kernel::CancelTimer(const std::shared_ptr<Timer>& timer)
{
    std::lock_guard held(g_dispatcher);
    const bool was = timer->running;
    timer->running = false;
    timer->generation++;
    return was;
}
