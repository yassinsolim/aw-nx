#pragma once
#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

// Kernel objects and the waits on them.
//
// Nt* calls name an object by handle and Ke* calls by the address of its
// dispatcher header in guest memory. On the console the two are one object --
// ObReferenceObjectByHandle turns a handle into that address -- and here too:
// every object lives in the handle table, and a header in guest memory names
// its object by writing the handle and a signature into its wait list, as
// Xenia does. A header the title initialises (or initialises again) inline has
// its own wait list there instead, and is taken up as a new object with the
// type and signal state it holds.
//
// Waits follow NT's dispatcher: one lock guards every object's state, a wait
// on several objects is satisfied atomically, and a waiting thread sleeps
// until something it waits on is signalled rather than polling.
//
// An event without a dispatcher header in guest memory is the exception: its
// state is atomic, and setting, clearing or taking it while nobody sleeps on
// it does not take the lock. The title sets and clears its job events
// thousands of times a frame from every thread, and on Horizon a contended
// mutex is handed to a waiter that may not run for a while, so one global lock
// there kept guest threads blocked a fifth to nearly half of their time.
namespace kernel
{
    // The pseudo-handles the kernel defines for "the caller": NT's
    // NtCurrentProcess() is -1 and NtCurrentThread() -2, the title's
    // GetCurrentThread().
    inline constexpr uint32_t kCurrentProcessHandle = 0xFFFFFFFFu;
    inline constexpr uint32_t kCurrentThreadHandle  = 0xFFFFFFFEu;

    struct Dispatcher;
    struct Event;

    struct Object
    {
        virtual ~Object() = default;
        virtual const char* TypeName() const { return "object"; }
        // This as what a wait or a set needs, null when it is not one. Every
        // wait and set of a handle asks, thousands of times a frame, and a
        // dynamic_cast walks the classes' names to answer.
        virtual Dispatcher* AsDispatcher() { return nullptr; }
        virtual Event* AsEvent() { return nullptr; }
        uint32_t handle = 0;
        uint32_t guestHeader = 0;   // the dispatcher header, once it has one

        const char* creatorThread = nullptr;
        uint32_t creatorLr = 0;
        // For the wait report only; written without the lock, so approximate.
        std::atomic<const char*> lastSignalerThread{ nullptr };
        std::atomic<uint32_t> lastSignalerLr{ 0 };
        std::atomic<uint32_t> setCounter{ 0 };
        std::atomic<uint32_t> resetCounter{ 0 };
    };

    struct WaitBlock;

    // An object a thread can wait on. Its state is guarded by the dispatcher
    // lock, which every member below expects to be held.
    struct Dispatcher : Object
    {
        Dispatcher* AsDispatcher() final { return this; }
        virtual bool Signalled(uintptr_t thread) const = 0;
        // What satisfying a wait does: an auto-reset event resets, a semaphore
        // counts down, a mutant is taken.
        virtual void Satisfy(uintptr_t) {}
        // Signalled and satisfied as one step, for a wait on any of several.
        virtual bool Acquire(uintptr_t thread)
        {
            if (!Signalled(thread)) return false;
            Satisfy(thread);
            return true;
        }
        // Gives back what Acquire took, when a wait for all of several could
        // not have them all after all.
        virtual void Unsatisfy(uintptr_t) {}
        // Without the dispatcher lock: 1 if a wait on this alone is satisfied
        // (and the object satisfied), 0 if it is not, -1 if only the lock can say.
        virtual int AcquireUnlocked(uintptr_t) { return -1; }
        // Wakes every thread waiting on this object to look again.
        void Wake();
        std::vector<WaitBlock*> waiters;
        // How many threads are registered in `waiters`; read without the lock.
        std::atomic<uint32_t> waiting{ 0 };
    };

    struct Event : Dispatcher
    {
        std::atomic<bool> signalled{ false };
        bool manualReset = true;   // a notification event; false is synchronization
        const char* TypeName() const override { return "event"; }
        Event* AsEvent() final { return this; }
        bool Signalled(uintptr_t) const override { return signalled.load(); }
        void Satisfy(uintptr_t) override;
        bool Acquire(uintptr_t) override;
        void Unsatisfy(uintptr_t) override;
        int AcquireUnlocked(uintptr_t) override;
        // Return the previous state. Take the dispatcher lock themselves when
        // the event has a guest header or a thread is waiting on it.
        bool Set(const char* thread = nullptr, uint32_t lr = 0);
        bool Reset(const char* thread = nullptr, uint32_t lr = 0);
        // Lets go the threads waiting on it at this moment (one, for an event
        // that resets itself) and leaves it not set: NtPulseEvent. A thread
        // waiting for all of several objects is not let go by it.
        bool Pulse(const char* thread = nullptr, uint32_t lr = 0);
    };

    struct Semaphore : Dispatcher
    {
        int32_t count = 0;
        int32_t limit = 0x7FFFFFFF;
        const char* TypeName() const override { return "semaphore"; }
        bool Signalled(uintptr_t) const override { return count > 0; }
        void Satisfy(uintptr_t) override { count--; }
        void Unsatisfy(uintptr_t) override { count++; }
        // Returns the previous count. Takes the dispatcher lock itself.
        int32_t Release(int32_t delta, bool* limitExceeded = nullptr);
    };

    // Owned by one thread at a time, which may take it again as often as it
    // likes and has to release it as often.
    struct Mutant : Dispatcher
    {
        uintptr_t owner = 0;
        uint32_t depth = 0;
        const char* TypeName() const override { return "mutant"; }
        bool Signalled(uintptr_t thread) const override { return !owner || owner == thread; }
        void Satisfy(uintptr_t thread) override { owner = thread; depth++; }
        void Unsatisfy(uintptr_t) override { if (depth && --depth == 0) owner = 0; }
        // Returns the previous depth. Takes the dispatcher lock itself.
        int32_t Release();
    };

    // Signalled when it falls due, and again every period after if it has one.
    struct Timer : Event
    {
        uint64_t generation = 0;   // a later Set or Cancel overrides an earlier one
        bool running = false;
        const char* TypeName() const override { return "timer"; }
    };

    // The caller's identity for mutant ownership: stable for the thread's life.
    uintptr_t CurrentThread();

#ifdef MW2_SWITCH
    // Horizon's mutex hands itself to the first thread waiting for it, and
    // holds every other thread off while that one waits for a core -- which,
    // with the title's threads keeping every core busy, took 0.8 ms a time.
    // This one goes to whichever thread asks first once it is free: it looks a
    // few times, then sleeps on the address of its word until an unlock.
    //
    // It is one lock for every wait and set of the title's, and a thread that
    // holds it may be stopped by a thread of higher priority on its core: the
    // sound's threads that want it then sleep until the holder, the title's
    // lowest, gets a core again. MW2_DISPATCH_INHERIT=1 (off unless set) makes
    // the sleep Horizon's own arbitrated lock, with which the kernel runs the
    // holder at the priority of the highest thread waiting for it (the word is
    // then libnx's Mutex: the holder's handle); it still looks a few times
    // first. Read at the first lock and never again: the two words differ.
    class DispatcherMutex
    {
    public:
        void lock()
        {
            if (Inherits()) { LockInheriting(); return; }
            uint32_t free = 0;
            if (!word_.compare_exchange_strong(free, 1, std::memory_order_acquire)) LockSlow();
        }
        bool try_lock()
        {
            if (Inherits()) return TryInheriting();
            uint32_t free = 0;
            return word_.compare_exchange_strong(free, 1, std::memory_order_acquire);
        }
        void unlock()
        {
            if (Inherits()) { UnlockInheriting(); return; }
            if (word_.exchange(0, std::memory_order_release) == 2) WakeOne();
        }

    private:
        static bool Inherits()
        {
            static const bool on = InheritsAsked();
            return on;
        }
        static bool InheritsAsked();
        void LockSlow();
        void WakeOne();
        void LockInheriting();
        bool TryInheriting();
        void UnlockInheriting();
        std::atomic<uint32_t> word_{ 0 };   // 0 free, 1 held, 2 held and a thread may sleep on it
    };
#else
    using DispatcherMutex = std::mutex;
#endif

    // Time the calling thread has slept for the dispatcher lock, and in waits
    // for the title's objects (an event, a semaphore, a thread); and every
    // thread's sleeps for the lock and their time. The mixer's timing reads
    // them (MW2_MIXER_LOG); zero where nothing sleeps (a PC's std::mutex).
    uint64_t LockSleptNanoseconds();
    uint64_t WaitSleptNanoseconds();
    void LockSleeps(uint64_t& count, uint64_t& nanoseconds);
    // Time the calling thread spent waiting the title's other ways: for a
    // spin lock, in a delay it asked for (Sleep, a yield), for the XMA
    // decoder's lock. MW2_CORE_TRACE puts it beside a long mixer callback, so
    // that what is left of the callback's time is time it was ready and not
    // run.
    uint64_t OtherSleptNanoseconds();
    void NoteOtherSleep(uint64_t nanoseconds);

    // The dispatcher lock. Held while reading or changing a Dispatcher's state.
    DispatcherMutex& DispatcherLock();

    // X_STATUS_WAIT_0 + the index of the object that satisfied a wait for any
    // of them, X_STATUS_SUCCESS when a wait for all is satisfied, or
    // X_STATUS_TIMEOUT. `timeout100ns` is NT's: null waits for ever, negative
    // is relative and positive is an absolute system time.
    uint32_t Wait(Dispatcher* const* objects, uint32_t count, bool all,
                  const int64_t* timeout100ns);

    uint32_t InsertHandle(std::shared_ptr<Object> object, const char* creatorThread = nullptr, uint32_t creatorLr = 0);
    std::shared_ptr<Object> LookupHandle(uint32_t handle);
    bool CloseHandle(uint32_t handle);
    template <typename T>
    std::shared_ptr<T> LookupHandleAs(uint32_t handle)
    {
        return std::dynamic_pointer_cast<T>(LookupHandle(handle));
    }

    // LookupHandle without the handle table's lock for the objects threads
    // signal and wait on most: events, semaphores and mutants are remembered
    // per thread until any handle is closed. The object stays alive while
    // `hold` does or, for those, while this thread's next lookups leave it
    // remembered -- so use the pointer before looking up another handle.
    Object* LookupHandleFast(uint32_t handle, std::shared_ptr<Object>& hold);
    inline Event* LookupEventFast(uint32_t handle, std::shared_ptr<Object>& hold)
    {
        Object* object = LookupHandleFast(handle, hold);
        return object ? object->AsEvent() : nullptr;
    }

    // The object whose dispatcher header is at `guestAddress`, taken up from
    // the header if it does not name one yet. Null if the header's type is not
    // a dispatcher object this kernel knows.
    std::shared_ptr<Dispatcher> ObjectAt(uint32_t guestAddress);
    template <typename T>
    std::shared_ptr<T> ObjectAtAs(uint32_t guestAddress)
    {
        return std::dynamic_pointer_cast<T>(ObjectAt(guestAddress));
    }
    // Gives `object` the header at `guestAddress`, writing its type there.
    void AttachHeader(const std::shared_ptr<Object>& object, uint32_t guestAddress,
                      uint8_t type);
    // The object's dispatcher header, made in guest memory if it has none:
    // what ObReferenceObjectByHandle hands back.
    uint32_t HeaderOf(const std::shared_ptr<Object>& object);

    // Schedules a timer: due after `due100ns` (NT's sign convention), then
    // every `periodMs` if that is not zero. Returns whether it was running.
    bool SetTimer(const std::shared_ptr<Timer>& timer, int64_t due100ns, uint32_t periodMs);
    bool CancelTimer(const std::shared_ptr<Timer>& timer);
}
