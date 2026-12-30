#pragma once
// What the shared runtime asks of Horizon, the Switch's system, declared
// without libnx's headers: <switch.h> brings u8/u32/Result/BIT and the like
// into every file that includes it, and the runtime's sources have names of
// their own. Everything here is defined in runtime/switch/.
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace horizon
{
    // The applet, the network, the log: main's first call, before the runtime.
    void Initialise(int argc, char** argv);
    void Shutdown();

    // The applet's messages -- the HOME menu, sleep, an exit request. From the
    // presenter's loop (once a boost may hold a clock a thread of
    // system_switch.cpp's reads them instead, and gives back what the boosts
    // hold before the system suspends the game behind the HOME menu:
    // home_watch.h); false once the system has asked the game to close.
    bool Pump();
    bool Running();
    // Whether the game is in front: not behind the HOME menu, where the GPU
    // may not present.
    bool InFocus();

    // nwindowGetDefault(), as VkViSurfaceCreateInfoNN::window takes it.
    void* Window();
    // Lets the system record the game's video (capture button, SysDVR); after
    // the switches are read, before the first frame.
    void StartRecording();
    // The picture the swapchain is made at.
    void ScreenSize(uint32_t& width, uint32_t& height);
    bool Docked();

    // The clocks MW2_CLOCKS chose (clock_choice.h: the console's own, which
    // the game only reads, unless the player chose Nintendo's highest or the
    // overclock), after the switches are read; and the system's own again,
    // first on every way out.
    void SetClocks();
    void RestoreClocks();

    // The temporary CPU boost (load_boost.h): the CPU alone at Nintendo's
    // highest while the title starts up, loads a level, plays a movie or
    // shows an in-engine cutscene, and
    // the console's own again after, through the clock code MW2_CLOCKS=max
    // uses. `raise` takes the clock and `why` is the log's words for it;
    // otherwise it gives it back, `seconds` after the raise. `number` counts
    // the raises. False for a raise not made: Horizon-OC's answers are not
    // known here, or the CPU override it holds is the player's.
    bool LoadBoost(bool raise, const char* why, uint32_t number, double seconds);
    // The film boost beside it (load_boost.h): the graphics chip and the
    // memory at Nintendo's highest while a level loads or a movie with sound
    // plays, or for the sharper cutscene an in-engine cutscene, in the hand,
    // the same way, each clock on its own: one whose override in Horizon-OC
    // is the player's is left, and the other is still taken. Returns the
    // clocks taken or given back, a bit each (load_boost.h's Bit); 0 for a
    // raise of neither.
    uint32_t FilmBoost(bool raise, const char* why, uint32_t number, double seconds);

    // The switches the Android app sets for a player, where .env has not:
    // the pipeline and shader caches on the SD card, and pipelines compiled
    // off the renderer's thread. After .env is read, before the renderer.
    void ApplyDefaults();

    // The console's IPv4 address and netmask, host byte order. False offline.
    bool NetworkAddress(uint32_t& address, uint32_t& netmask);

    // Time the calling thread has run on a core, for the diagnostics that
    // elsewhere read CLOCK_THREAD_CPUTIME_ID (newlib has no such clock).
    uint64_t ThreadCpuNanoseconds();

    // MW2_CORE_TRACE=1 (switch/core_trace.cpp): a `cores:` line a second with
    // each core's busy share (every process's: the kernel's count of that
    // core's idle time, read there by a thread kept on it), and each of the
    // game's registered threads' share of a core, the cores its time went to,
    // its priority, the cores it may use, and the file reads it waited for;
    // with the film's steps and decode beside them. Off, each hook below is a
    // load of a flag. CoreTraceStart: once the switches are read.
    // CoreTraceThread: the calling thread, as crash::RegisterThread names it
    // ("guest thread 13 (routine ...)", "recorder"); CoreTraceThreadEnded as
    // it goes. CoreTraceNamed: the title named its thread `guest` (kernel's
    // ThreadNamed). CoreTraceMark: the calling thread is about to wait or
    // sleep, and the time it ran since its last mark is put on the core it is
    // on. CoreTraceReadBegin / End: a file read on the calling thread (0 when
    // off); `film` 1 for a film's read from the card, 2 for one the read-ahead
    // answered (MW2_FILM_READAHEAD). CoreTraceStep: the title stepped a film
    // frame decoded in `decodeMs`. CoreTraceCore: the core the calling thread
    // is on, -1 when off; CoreTraceMixer: the mixer's callback took `tookNs`,
    // begun on core `began`, `cpuNs` of it on a core, `waitNs` waiting for the
    // title's objects and `otherNs` the title's other ways (kernel's
    // OtherSleptNanoseconds): logged when it was long, the rest of it being
    // time off its core that none of those counts -- ready and not run, or
    // asleep in a host lock or a system request (MW2_MIXER_TRACE says which).
    void CoreTraceStart();
    void CoreTraceThread(const char* name);
    void CoreTraceThreadEnded();
    void CoreTraceNamed(uint32_t guest, const char* name);
    void CoreTraceMark();
    uint64_t CoreTraceReadBegin();
    void CoreTraceReadEnd(uint64_t began, uint64_t bytes, int film);
    void CoreTraceStep(double decodeMs);
    int CoreTraceCore();
    void CoreTraceMixer(int began, uint64_t tookNs, uint64_t cpuNs, uint64_t waitNs, uint64_t otherNs);
    // The registered thread whose handle this is, as the `cores:` line names
    // it ("Database#13", "audio worker@42"); false for a thread not registered.
    bool ThreadLabel(uint32_t handle, char* out, size_t size);
    // The threads crash::RegisterThread knows (an ended one stays), oldest
    // first, the newest `most` where more are: MW2_MIXER_TRACE's look at every
    // thread. Their count.
    struct RegisteredThread
    {
        const char* name;
        uint32_t handle;
    };
    size_t RegisteredThreads(RegisteredThread* out, size_t most);

    // MW2_MIXER_TRACE=1 (switch/mixer_trace.cpp): where a long callback of the
    // audio mixer's spends its time and what holds it. MixerTraceStart: once
    // the switches are read. MixerTraceThread: the mixer's thread, as it
    // starts. MixerTraceCallback: around the title's callback (`tookNs` at its
    // end). MixerStep: a host step the callback takes, timed on the mixer's
    // thread and nowhere else (the kinds below). MixerTraceIoBegin / End: a
    // read of the title's files or a write of the log's to the card, on any
    // thread (0 when off). MixerTraceNameThread: a thread of the runtime's that
    // crash::RegisterThread does not know (the log's writer). MixerTraceReport:
    // the totals by step, at the run's end.
    enum class MixerStepId : uint8_t
    {
        kSetEvent,        // KeSetEvent: XAudio2's thread woken
        kWaitObjects,     // KeWaitForMultipleObjects: XAudio2's thread waited for
        kHeaderLock,      // the kernel objects' header lock (kernel::ObjectAt)
        kLockSleep,       // asleep for the dispatcher lock
        kWaitSleep,       // asleep in the wait itself
        kSubmit,          // XAudioSubmitRenderDriverFrame
        kSoundLine,       // MW2_TRACE_MOVIES's line for the frame: a log line
        kAudoutHeld,      // what audout holds (horizon::audio::QueuedFrames)
        kAudoutWrite,     // the frame to audout (horizon::audio::Write)
        kVoice,           // the other players' voices mixed in
        kSinkLock,        // the sink's lock
        kReleased,        // audoutGetReleasedAudioOutBuffer
        kAppend,          // audoutAppendAudioOutBuffer
        kDryLine,         // "audout: nothing left to play": a log line
        kCount
    };
    enum : int { kIoTitleRead = 0, kIoFilmRead = 1, kIoLogFlush = 2, kIoLogWrite = 3 };
    extern std::atomic<bool> g_mixerTraceOn;
    void MixerTraceStart();
    void MixerTraceThread();
    void MixerTraceCallback(bool begins, uint64_t tookNs);
    bool MixerStepBegin(MixerStepId id);
    void MixerStepEnd();
    class MixerStep
    {
    public:
        explicit MixerStep(MixerStepId id)
        {
            if (g_mixerTraceOn.load(std::memory_order_relaxed)) on_ = MixerStepBegin(id);
        }
        ~MixerStep()
        {
            if (on_) MixerStepEnd();
        }
        MixerStep(const MixerStep&) = delete;
        MixerStep& operator=(const MixerStep&) = delete;

    private:
        bool on_ = false;
    };
    uint64_t MixerTraceIoBegin();
    void MixerTraceIoEnd(uint64_t began, uint64_t bytes, int kind);
    void MixerTraceNameThread(const char* name);
    void MixerTraceReport();

    // The log (MW2_LOG_FILE; switch/log_switch.cpp): stderr to `path`. With
    // MW2_LOG_QUEUE (on unless 0) a logging thread hands its line to memory
    // and a thread of the log's writes it to the card, so that no thread waits
    // for the card to log; 0, the old way (stdio's 64 KB buffer, written with
    // stderr's lock held). False when the file cannot be opened. LogDirect:
    // what the log holds goes to the card now, and every line after it waits
    // for no thread but for the next LogDirect or exit's flushes -- at a fault
    // and on every way out.
    bool OpenLog(const char* path, bool append);
    void LogDirect();

    // What malloc can still give, in bytes. The process takes all of its
    // memory at the start, so this, not the system's figure, is what is left:
    // the guest's memory, the driver's and the runtime's all come out of it.
    uint64_t HeapFree();

    // The largest piece malloc gives now, halving from 64 MB down to 1 MB:
    // zero below that. What the driver's memory of a texture's block needs
    // is one piece (NVK's memalign), however much is free in all.
    uint64_t LargestPiece();

    // The heap in two (switch/heap_switch.cpp, heap_zone.h): pieces of 1 MB or
    // more from a zone at its end, the rest from malloc. ConfigureHeap reads
    // MW2_HEAP_ZONE and MW2_HEAP_CENSUS, once the settings are loaded and
    // before the first large piece is asked for. HeapZoneFree: what is free
    // inside the zone, which HeapFree counts. LogHeap: the zone in a line.
    // The census, when it is on, is logged from HeapTick (the heartbeat's
    // thread) 75 s after HeapLevelChanged and after the level's first
    // HeapShort.
    void ConfigureHeap();
    uint64_t HeapZoneFree();
    void LogHeap();
    void HeapLevelChanged();
    void HeapShort();
    void HeapTick();

    // The device memory NVK holds for the game now and at most (its
    // allocations out of the heap, imports aside): switch/nvk_log_switch.cpp.
    // Not on the Switch 2, whose driver is not wrapped.
    uint64_t DriverMemory(uint64_t* most = nullptr);

    // What NVK keeps of the memory given back to it, to hand out again at the
    // same size (its cache of backing stores, up to 128 MB, which
    // DriverMemory does not count); and that, back to the heap now, with
    // what it held. Zero before the driver's first allocation.
    uint64_t DriverCache();
    uint64_t TrimDriverCache();

    // The threads platform::StartThread has running, their stacks, and what a
    // start needs that may run out: malloc's largest piece, room in the stack
    // region, the system's thread limit. Logged with `why`.
    void LogThreads(const char* why);

    // Has the system end this application and start it again, when it is
    // installed as a title of its own; otherwise it returns.
    void RestartProgram();

    // The HOME menu's Close Software on the Switch 2: the process ends at
    // once, asking the system to close the application, with none of the
    // run's end (the caches are saved every ten seconds as the game goes).
    // The system ends a process that takes longer, and under kaiHEN that is
    // an error at the HOME menu.
    [[noreturn]] void CloseNow(const char* why);

    // The title asked for another start -- of `xex`, default.xex or
    // default_mp.xex -- which a homebrew program cannot make itself: hbloader
    // takes another program only from a process with no other threads, and a
    // new process starts the homebrew menu. The title is left in next.txt, the
    // launcher (switch/launcher) starts it when the player opens the game
    // again, and the player is told so, with the message of the error the title
    // stopped with when it left one (launch_data.h). The caller then ends the
    // process. `xex` may be launch_data::kStayInLauncher instead: nothing is
    // started, and the launcher shows the message.
    void HandOver(const char* xex, const char* error);

    namespace input
    {
        // XINPUT_GAMEPAD's fields, as kernel/input.cpp hands them to the title.
        struct Pad
        {
            uint16_t buttons = 0;
            uint8_t leftTrigger = 0, rightTrigger = 0;
            int16_t leftX = 0, leftY = 0, rightX = 0, rightY = 0;
        };
        // User 0 is the handheld and the first controller together.
        bool Poll(uint32_t user, Pad& out);
        bool Connected(uint32_t user);
        void Rumble(uint32_t user, uint16_t low, uint16_t high);
    }

    // The calling thread runs above every other of the game's: the sound's
    // threads, the mixer and the title's audio threads it waits for, which
    // late are a gap in the sound (apu/audio.cpp, apu/xma.cpp).
    void RaiseAudioPriority();
    // The audio mixer's own thread: the sound's priority and cores, or what
    // MW2_MIXER_PRIORITY and MW2_MIXER_CORE ask for it (platform_switch.cpp).
    void RaiseMixerPriority();

    namespace audio
    {
        // audout, 48 kHz stereo 16-bit.
        bool Open();
        // `frames` is samples per channel; the buffer is interleaved 5.1 float.
        void Write(const float* samples, uint32_t frames);
        // What audout holds and has not played yet, in 256-sample frames.
        uint32_t QueuedFrames();
        // What it should hold when the mixer is on time, and that with what
        // the mixer's lateness lately asks for on top (MixedLate): the mixer
        // keeps it there (apu/audio.cpp), as it does Android's sink.
        uint32_t DeviceFrames();
        uint32_t CushionFrames();
        // How late the mixer finished a frame, after it handed it over.
        void MixedLate(int64_t nanoseconds);
        // The times audout had nothing left to play.
        uint64_t Underruns();
    }
}
