#pragma once
namespace crash
{
    void Install();

    // Every guest thread registers itself so the watchdog can show where all of
    // them are, not just the one that happened to be running. A stall is nearly
    // always one thread waiting on another.
    void RegisterThread(const char* name);
    // The label this thread registered, or null.
    const char* CurrentThreadName();
    void UnregisterThread();

    // Defined by the runtime; called before aborting, so a run that ends on a
    // fault still prints the end-of-run reports.
    void OnFault();

    // Start-up, a step at a time: a line of the log before each thing that
    // can end the process without a word (the system killing it for memory,
    // a graphics driver aborting), so the log's last line names it, and a
    // fault's report quotes the last one. `name` is a short fixed word that
    // outlives the call. MW2_DEBUG_CRASH_AT=<name> faults there on purpose.
    void Step(const char* name, const char* what);
    const char* LastStep();

    // The guest never returns, so nothing else can end the process tidily.
    // Safe to call from any thread, including one the shutdown will join.
    void RequestExit(const char* why);
#ifdef MW2_SWITCH
    // The HOME menu's Close Software on the Switch: as RequestExit, less
    // everything the system does itself when a process ends. The threads
    // that draw stop, the caches and the end reports are written, and the
    // process ends with its Vulkan objects, device and instance as they
    // are. Destroying them took 4 to 9 of the 15 seconds the system allows
    // (2 Dec 2026: closes of 7.6 to 14.0 s, and one of eleven that ran over,
    // which the HOME menu reports as an error).
    void RequestClose(const char* why);
#endif

    // Dumps the backtrace of the calling thread and signals all other registered
    // threads to dump their backtraces.
    void DumpAllThreads(const char* reason = nullptr);

    // Background thread that monitors for hangs (e.g. stalled GPU ring batches).
    void StartHangMonitor();
    void StopHangMonitor();
}

