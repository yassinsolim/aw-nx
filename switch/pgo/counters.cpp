// The counters' runtime for Horizon: what a library built with -DAW_NX_PGO=generate (switch/ppc/CMakeLists.txt,
// PGO=generate in switch/build_ppc.sh) needs beside clang's counters. compiler-rt has a runtime for a hosted
// program, which writes its profile from an exit handler to a path of the build machine; neither is a console's.
//
// clang -fprofile-generate puts a record and an array of counters for every function into sections of the
// program (__llvm_prf_data, __llvm_prf_cnts) and the functions' names into a third (__llvm_prf_names), each of
// which the linker brackets with __start_ and __stop_ symbols. A raw profile is the three written out behind a
// header. This writes one as llvm-profdata of the same LLVM reads it, to
//     <the game's folder>/pgo/<title>_<n>.profraw        (sdmc:/aw-nx/pgo/awmp17_1.profraw)
// where n is the first number no earlier run took:
//   - every MW2_PGO_PERIOD seconds (60; 0 never), from a thread of its own, the whole run so far each time (the
//     counts only grow), into a .tmp file that then takes the name: a write cut short leaves the one before it;
//   - not at the end. The runtime's ways out call no exit handlers and a console's game is closed from HOME, so
//     a run counts as far as its last write: the log's "pgo: written" line says when that was.
// The header's fields and the record are the compiler's own (profile/InstrProfData.inc in its resource folder);
// the order of the file's parts is LLVM 18's, raw version 9, and another version does not compile.
// llvm-profdata merges the files of several runs into the profile -DAW_NX_PGO=use reads
// (switch/pgo/pgo_check.py --merge).
//
// The writer's thread starts at the title's first call of RtlEnterCriticalSection, which the generated code of
// this build makes through here: the first moment known to come after the runtime is up. A thread made from a
// constructor would pass the runtime's wrapper of threadCreate before that wrapper's own globals exist.
//
// Indirect calls' targets are not counted (-mllvm -disable-vp): compiler-rt's value profiling allocates as it
// counts and is not written for Horizon, so no indirect call is turned into a direct one by the profile.
//
// The file a period, numbered by run, through a .tmp, is how sa2-nx and banjo-nx kept GCC's counters on a
// console (app/src/banjo_pgo.cpp on this repository's `rebase` branch, GPL-3.0); tests/pgo_counters_test.py
// reads a profile this wrote with llvm-profdata, beside one compiler-rt wrote of the same program.
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__SWITCH__)
#include "switch/home.h"
#endif

// The profile's constants, then its record and header, as this compiler lays them out.
#include <profile/InstrProfData.inc>
#if INSTR_PROF_RAW_VERSION != 9
#error "switch/pgo/counters.cpp writes LLVM 18's raw profile (version 9); see compiler-rt's InstrProfilingWriter.c"
#endif
enum ValueKind
{
#define VALUE_PROF_KIND(Enumerator, Value, Descr) Enumerator = Value,
#include <profile/InstrProfData.inc>
};
typedef void* IntPtrT;
struct alignas(INSTR_PROF_DATA_ALIGNMENT) __llvm_profile_data
{
#define INSTR_PROF_DATA(Type, LLVMType, Name, Initializer) Type Name;
#include <profile/InstrProfData.inc>
};
struct __llvm_profile_header
{
#define INSTR_PROF_RAW_HEADER(Type, Name, Initializer) Type Name;
#include <profile/InstrProfData.inc>
};

struct PPCContext;
extern "C"
{
    // Every file compiled with counters refers to this, as what brings compiler-rt's runtime into a link.
    __attribute__((visibility("hidden"))) int __llvm_profile_runtime = 0;
    // The version and the kind of counters, which every such file defines.
    __attribute__((visibility("hidden"))) extern const uint64_t __llvm_profile_raw_version;
    // The linker's brackets of the three sections.
    __attribute__((visibility("hidden"))) extern const __llvm_profile_data __start___llvm_prf_data[];
    __attribute__((visibility("hidden"))) extern const __llvm_profile_data __stop___llvm_prf_data[];
    __attribute__((visibility("hidden"))) extern const char __start___llvm_prf_cnts[];
    __attribute__((visibility("hidden"))) extern const char __stop___llvm_prf_cnts[];
    __attribute__((visibility("hidden"))) extern const char __start___llvm_prf_names[];
    __attribute__((visibility("hidden"))) extern const char __stop___llvm_prf_names[];

    // The runtime's (runtime/kernel/sync.cpp), which the title's calls reach after this file's.
    void __imp__RtlEnterCriticalSection(PPCContext& __restrict ctx, uint8_t* base);
    void mw2_pgo_RtlEnterCriticalSection(PPCContext& __restrict ctx, uint8_t* base);
    // Writes the profile now; 0 when it is whole on the card. For a caller that knows a better moment than the
    // period's; asked before the title's first critical section, it starts what that would have.
    int mw2_pgo_write(void);
}

namespace
{
    // The names the header's initialisers use (InstrProfData.inc, INSTR_PROF_RAW_HEADER).
    uint64_t __llvm_profile_get_magic()
    {
        return sizeof(void*) == sizeof(uint64_t) ? (INSTR_PROF_RAW_MAGIC_64) : (INSTR_PROF_RAW_MAGIC_32);
    }
    uint64_t __llvm_profile_get_version() { return __llvm_profile_raw_version; }
    uint64_t __llvm_write_binary_ids(void*) { return 0; }   // none: nothing here matches a profile to a build by id

    // What compiler-rt pads each part to.
    uint64_t Padding(uint64_t size) { return 7 & (sizeof(uint64_t) - size % sizeof(uint64_t)); }

    struct Parts
    {
        const __llvm_profile_data* DataBegin = __start___llvm_prf_data;
        const char* CountersBegin = __start___llvm_prf_cnts;
        const char* NamesBegin = __start___llvm_prf_names;
        uint64_t NumData = uint64_t(__stop___llvm_prf_data - __start___llvm_prf_data);
        uint64_t CountersSize = uint64_t(__stop___llvm_prf_cnts - __start___llvm_prf_cnts);
        uint64_t NamesSize = uint64_t(__stop___llvm_prf_names - __start___llvm_prf_names);
    };

    // The whole profile to an open file. False as soon as a write falls short.
    bool WriteProfile(std::FILE* file, uint64_t& bytes)
    {
        const Parts parts;
        const __llvm_profile_data* const DataBegin = parts.DataBegin;
        const char* const CountersBegin = parts.CountersBegin;
        const char* const NamesBegin = parts.NamesBegin;
        // No bitmaps (they are the coverage of conditions, which this build does not ask for).
        const char* const BitmapBegin = reinterpret_cast<const char*>(DataBegin);
        const uint64_t NumData = parts.NumData;
        const uint64_t NumCounters = parts.CountersSize / sizeof(uint64_t);
        const uint64_t NumBitmapBytes = 0;
        const uint64_t NamesSize = parts.NamesSize;
        const uint64_t PaddingBytesBeforeCounters = 0;
        const uint64_t PaddingBytesAfterCounters = Padding(parts.CountersSize);
        const uint64_t PaddingBytesAfterBitmapBytes = Padding(NumBitmapBytes);
        const uint64_t PaddingBytesAfterNames = Padding(NamesSize);

        __llvm_profile_header Header;
#define INSTR_PROF_RAW_HEADER(Type, Name, Initializer) Header.Name = Initializer;
#include <profile/InstrProfData.inc>

        static const char zeros[sizeof(uint64_t)] = {};
        const struct { const void* data; uint64_t size; } pieces[] = {
            { &Header, sizeof Header },
            { DataBegin, NumData * sizeof(__llvm_profile_data) },
            { zeros, PaddingBytesBeforeCounters },
            { CountersBegin, parts.CountersSize },
            { zeros, PaddingBytesAfterCounters },
            { zeros, PaddingBytesAfterBitmapBytes },
            { NamesBegin, NamesSize },
            { zeros, PaddingBytesAfterNames },
        };
        // Through a copy, never from the counters themselves: Horizon takes the
        // write permission off the memory a file is written from while it is
        // written, newlib hands it a long piece where it lies, and a game thread
        // counting in that moment would fault.
        static char copy[64 << 10];
        bytes = 0;
        for (const auto& piece : pieces)
        {
            for (uint64_t at = 0; at < piece.size;)
            {
                const size_t some = size_t(piece.size - at < sizeof copy ? piece.size - at : sizeof copy);
                std::memcpy(copy, static_cast<const char*>(piece.data) + at, some);
                if (std::fwrite(copy, 1, some, file) != some) return false;
                at += some;
            }
            bytes += piece.size;
        }
        return true;
    }

    pthread_mutex_t g_writing = PTHREAD_MUTEX_INITIALIZER;   // one write at a time
    std::atomic<bool> g_started{ false };
    char g_path[512];        // this run's file; empty until the folder is known to take one
    char g_temporary[520];
    unsigned g_writes = 0;
    unsigned g_period = 60;

    double Milliseconds()
    {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return double(now.tv_sec) * 1e3 + double(now.tv_nsec) / 1e6;
    }

    bool Exists(const char* path)
    {
        struct stat st;
        return stat(path, &st) == 0;
    }

    // This run's file: the first number that neither a profile nor a .tmp of an earlier run has.
    void ChooseFile()
    {
        const char* folder = std::getenv("MW2_PGO_DIR");
        if (!folder || !*folder)
        {
#if defined(__SWITCH__)
            folder = home::At("pgo");
#else
            folder = "pgo";
#endif
        }
        mkdir(folder, 0777);
        for (unsigned run = 1; run < 100000; run++)
        {
            std::snprintf(g_path, sizeof g_path, "%s/%s_%u.profraw", folder, MW2_PGO_TITLE, run);
            std::snprintf(g_temporary, sizeof g_temporary, "%s.tmp", g_path);
            if (!Exists(g_path) && !Exists(g_temporary)) return;
        }
        g_path[0] = '\0';
    }

    void* Writer(void*)
    {
        for (;;)
        {
            sleep(g_period);
            mw2_pgo_write();
        }
        return nullptr;
    }

    void Start()
    {
        if (g_started.exchange(true)) return;
        if (const char* period = std::getenv("MW2_PGO_PERIOD")) g_period = unsigned(std::strtoul(period, nullptr, 10));
        pthread_mutex_lock(&g_writing);
        ChooseFile();
        pthread_mutex_unlock(&g_writing);
        const Parts parts;
        std::fprintf(stderr, "[i] pgo: this build counts what the recompiled code runs: %llu functions, %llu counters"
                             " (%.1f MB with their records); it is slower than a player's build and not for playing\n",
                     (unsigned long long)parts.NumData, (unsigned long long)(parts.CountersSize / sizeof(uint64_t)),
                     double(parts.CountersSize + parts.NumData * sizeof(__llvm_profile_data)) / 1048576.0);
        if (!g_path[0])
        {
            std::fprintf(stderr, "[w] pgo: no file name is free for this run's profile: nothing will be written\n");
            return;
        }
        if (!g_period)
        {
            std::fprintf(stderr, "[i] pgo: MW2_PGO_PERIOD=0: no profile is written\n");
            return;
        }
        pthread_t thread;
        const int failed = pthread_create(&thread, nullptr, Writer, nullptr);
        if (failed)
        {
            std::fprintf(stderr, "[w] pgo: the writer's thread could not be made (%s): nothing will be written\n",
                         std::strerror(failed));
            return;
        }
        pthread_detach(thread);
        std::fprintf(stderr, "[i] pgo: the profile goes to %s every %u s, whole each time; a run counts up to its last"
                             " \"pgo: written\" line\n", g_path, g_period);
    }
}

int mw2_pgo_write(void)
{
    if (!g_started.load(std::memory_order_relaxed)) Start();
    pthread_mutex_lock(&g_writing);
    if (!g_path[0])
    {
        pthread_mutex_unlock(&g_writing);
        return -1;
    }
    const double began = Milliseconds();
    static char buffer[1 << 20];   // the card is written a megabyte at a time, not a record at a time
    uint64_t bytes = 0;
    int error = 0;
    std::FILE* file = std::fopen(g_temporary, "wb");
    if (!file)
        error = errno ? errno : EIO;
    else
    {
        std::setvbuf(file, buffer, _IOFBF, sizeof buffer);
        const bool whole = WriteProfile(file, bytes);
        if (!whole) error = errno ? errno : EIO;
        if (std::fclose(file) != 0 && !error) error = errno ? errno : EIO;
        if (!error && std::rename(g_temporary, g_path) != 0)
        {
            // A file system that does not put one file in another's place.
            std::remove(g_path);
            if (std::rename(g_temporary, g_path) != 0) error = errno ? errno : EIO;
        }
    }
    if (error)
        std::fprintf(stderr, "[w] pgo: write %u failed (%s): %s is as the write before left it\n", g_writes + 1,
                     std::strerror(error), g_path);
    else
        std::fprintf(stderr, "[i] pgo: written %u: %s, %llu bytes in %.0f ms\n", ++g_writes, g_path,
                     (unsigned long long)bytes, Milliseconds() - began);
    pthread_mutex_unlock(&g_writing);
    return error ? -1 : 0;
}

void mw2_pgo_RtlEnterCriticalSection(PPCContext& __restrict ctx, uint8_t* base)
{
    if (!g_started.load(std::memory_order_relaxed)) [[unlikely]]
        Start();
    __imp__RtlEnterCriticalSection(ctx, base);
}
