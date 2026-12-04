// A stretch of the command stream kept in a file and played back (stream.h).
#include "stream.h"
#include <ppc_config.h>
#include "title.h"
#include "gpu.h"
#include "internal.h"
#include "memory_watch.h"
#include "../crash.h"
#include "../diagnostics.h"
#include "../guest.h"
#include "../image_move.h"
#include "../kernel/kernel.h"
#include "../log.h"
#include "vulkan/renderer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#elif defined(MW2_SWITCH)
#include "../platform.h"
#include <switch.h>
#else
#include <sched.h>
#include <time.h>
#endif

namespace
{
    using namespace gpu::detail;

    // ---- the file: a header, then records, each a kind and a size.
    //
    //   Processor   what the command processor carries (SaveProcessor)
    //   Heap        a heap's live blocks, whenever they have changed
    //   Pages       a run of 4 KB pages of guest memory that changed
    //   ZeroPages   the same, of pages that hold nothing
    //   Copy        a copy the image pool asked for (imagepool::AskedCopy)
    //   Start       the memory before it is the recording's first moment
    //   Batch       a batch of the ring to execute, after all of the above
    //   End
    constexpr char kMagic[8] = { 'M', 'W', '2', 'S', 'T', 'R', 'M', '1' };
    constexpr uint32_t kPage = 4096;
    constexpr uint32_t kRunPages = 256;
    constexpr uint32_t kGuestPages = 1u << 20;
    enum Kind : uint32_t { kProcessor = 1, kHeap, kPages, kZeroPages, kCopy, kStart, kBatch, kEnd };
    // Which executable the addresses are of.
    struct Header { char magic[8]; uint32_t entryPoint, heapBase, imageBytes, frames; };
    struct RecordHead { uint32_t kind, bytes; };
    struct PagesHead { uint32_t address, pages; };
    struct HeapHead { uint32_t heap, top, blocks; };
    // `idled`: the ring had stood empty for the ten laps after which the
    // consumer hands what it has to the recorder thread (gpu.cpp).
    struct BatchBody { uint32_t base, readIndex, mask, dwords, idled; };

    constexpr uint32_t kApertureBytes = (gpu::kRegisterCount * 4 + kPage - 1) & ~(kPage - 1);

    // ---- recording

    // A range of guest memory the file follows, and what the file holds of
    // it: a page that differs from the copy has been written since.
    struct Range
    {
        uint32_t from = 0, bytes = 0;           // whole pages
        uint32_t block = 0, blockBytes = 0;     // the general heap's block it is, or none
        std::vector<uint8_t> copy;              // as far as it has been looked at
    };

    enum class Stage { Unasked, Off, Waiting, On };

    struct Recorder
    {
        Stage stage = Stage::Unasked;
        std::FILE* file = nullptr;
        const char* path = nullptr;
        double after = 60;
        uint32_t frames = 120;
        // The register aperture, the image, the bank up to its high water
        // mark, then the heap's blocks.
        std::vector<Range> ranges;
        uint64_t generation[2] = { ~0ull, ~0ull };
        uint64_t swapsBefore = 0, firstSwap = 0, firstDraw = 0;
        bool swapInLast = false;
        BatchBody batch{};
        uint64_t batches = 0, pagesWritten = 0, firstPages = 0, lateBlocks = 0;
        std::vector<imagepool::AskedCopy> copies;
    };
    Recorder g_recorder;

    // The general heap is not the graphics chip's memory, and most of it is
    // never shown to it: what FromPhysical has answered with is. From the
    // first packet of the run, so that by the recording's first moment every
    // block the stream may name is one the file holds.
    std::mutex g_blocksLock;
    std::map<uint32_t, uint32_t> g_blocks;      // address -> size
    std::vector<uint32_t> g_blocksNew;          // not yet a range of the recorder's
    std::atomic<bool> g_recording{ false };
    // The consumer is in a batch the file will hold.
    thread_local bool t_inRecordedBatch = false;

    void Write(const void* bytes, size_t size)
    {
        Recorder& r = g_recorder;
        if (r.file && size && std::fwrite(bytes, 1, size, r.file) != size)
        {
            LOGE("stream: writing %s failed; the recording is not whole", r.path);
            std::fclose(r.file);
            r.file = nullptr;
        }
    }

    void WriteRecord(Kind kind, const void* body, size_t bytes, const void* more = nullptr, size_t moreBytes = 0)
    {
        const RecordHead head{ kind, uint32_t(bytes + moreBytes) };
        Write(&head, sizeof head);
        Write(body, bytes);
        Write(more, moreBytes);
    }

    bool Zero(const uint8_t* page)
    {
        uint64_t any = 0;
        for (uint32_t at = 0; at < kPage; at += 8)
        {
            uint64_t word;
            std::memcpy(&word, page + at, 8);
            any |= word;
        }
        return any == 0;
    }

    // Brings the range's copy up to date and writes the pages that changed,
    // and every page the copy had not got. The title goes on writing while
    // this looks: what a batch reads was in place before the ring's write
    // pointer moved past the batch, which is before this began, and a page
    // caught half written for a later batch differs again at the next look.
    void Look(Range& range)
    {
        Recorder& r = g_recorder;
        const uint8_t* now = guest::Base() + range.from;
        const size_t had = range.copy.size();
        if (had < range.bytes) range.copy.resize(range.bytes);
        uint8_t* copy = range.copy.data();
        uint32_t runFrom = 0, runPages = 0;
        bool runZero = false;
        const auto flush = [&] {
            if (!runPages) return;
            const PagesHead head{ range.from + runFrom, runPages };
            if (runZero) WriteRecord(kZeroPages, &head, sizeof head);
            else WriteRecord(kPages, &head, sizeof head, copy + runFrom, size_t(runPages) * kPage);
            r.pagesWritten += runPages;
            runPages = 0;
        };
        for (uint32_t at = 0; at < range.bytes; at += kPage)
        {
            if (at < had && std::memcmp(now + at, copy + at, kPage) == 0)
            {
                flush();
                continue;
            }
            std::memcpy(copy + at, now + at, kPage);
            const bool zero = Zero(copy + at);
            if (runPages && (zero != runZero || runPages == kRunPages)) flush();
            if (!runPages)
            {
                runFrom = at;
                runZero = zero;
            }
            runPages++;
        }
        flush();
    }

    constexpr size_t kFirstBlock = 3;

    Range& AddBlock(uint32_t from, uint32_t size)
    {
        Recorder& r = g_recorder;
        const uint32_t first = from & ~(kPage - 1);
        const uint32_t bytes = uint32_t((uint64_t(from) + size + kPage - 1) & ~uint64_t(kPage - 1)) - first;
        for (size_t i = kFirstBlock; i < r.ranges.size(); i++)
            if (r.ranges[i].block == from)
            {
                // The block that was there went and another came.
                r.ranges[i].bytes = bytes;
                r.ranges[i].blockBytes = size;
                r.ranges[i].copy.clear();
                return r.ranges[i];
            }
        r.ranges.push_back({ first, bytes, from, size, {} });
        return r.ranges.back();
    }

    // kernel::OnHeapResolved's, on whichever thread asked.
    void Resolved(uint32_t address)
    {
        // The image is followed whole.
        if (address < guest::kHeapBase) return;
        struct Last { uint64_t generation = ~0ull; uint32_t from = 0, size = 0; };
        thread_local Last last;
        const uint64_t generation = kernel::LiveGeneration(1);
        if (last.generation == generation && address - last.from < last.size) return;
        uint32_t from = 0, size = 0;
        if (!kernel::HeapBlockAt(address, from, size)) return;
        last = { generation, from, size };
        {
            std::lock_guard held(g_blocksLock);
            const auto [known, fresh] = g_blocks.try_emplace(from, size);
            if (!fresh && known->second == size) return;
            known->second = size;
            if (!t_inRecordedBatch)
            {
                g_blocksNew.push_back(from);
                return;
            }
        }
        // The consumer, in a batch the file will hold, which reads the block
        // now: it goes in ahead of the batch's own record.
        g_recorder.lateBlocks++;
        Look(AddBlock(from, size));
    }

    void WriteHeap(uint32_t heap)
    {
        Recorder& r = g_recorder;
        // The generation first: a change after it is written again.
        const uint64_t generation = kernel::LiveGeneration(heap);
        if (generation == r.generation[heap]) return;
        r.generation[heap] = generation;
        kernel::HeapBlocks blocks;
        kernel::LiveBlocks(heap, blocks);
        const HeapHead head{ heap, blocks.top, uint32_t(blocks.live.size()) };
        WriteRecord(kHeap, &head, sizeof head, blocks.live.data(),
                    blocks.live.size() * sizeof blocks.live[0]);
        if (!heap) return;
        // The general heap's blocks have moved: the ranges that were blocks
        // of it and are no more are let go.
        std::lock_guard held(g_blocksLock);
        for (size_t i = kFirstBlock; i < r.ranges.size();)
        {
            uint32_t from = 0, size = 0;
            if (kernel::HeapBlockAt(r.ranges[i].block, from, size) && from == r.ranges[i].block &&
                size == r.ranges[i].blockBytes)
            {
                i++;
                continue;
            }
            g_blocks.erase(r.ranges[i].block);
            r.ranges.erase(r.ranges.begin() + ptrdiff_t(i));
        }
    }

    bool Begin()
    {
        Recorder& r = g_recorder;
        r.file = std::fopen(r.path, "wb");
        if (!r.file)
        {
            LOGE("stream: %s cannot be written", r.path);
            return false;
        }
        std::setvbuf(r.file, nullptr, _IOFBF, 4u << 20);
        Header header{};
        std::memcpy(header.magic, kMagic, sizeof kMagic);
        header.entryPoint = T_ENTRY_POINT;
        header.heapBase = guest::kHeapBase;
        header.imageBytes = uint32_t(PPC_IMAGE_SIZE);
        header.frames = r.frames;
        Write(&header, sizeof header);
        std::vector<uint8_t> processor;
        SaveProcessor(processor);
        WriteRecord(kProcessor, processor.data(), processor.size());

        r.ranges.clear();
        r.ranges.push_back({ kRegisterAperture, kApertureBytes, 0, 0, {} });
        r.ranges.push_back({ uint32_t(PPC_IMAGE_BASE), uint32_t(PPC_IMAGE_SIZE) & ~(kPage - 1), 0, 0, {} });
        r.ranges.push_back({ guest::kPhysicalBase, 0, 0, 0, {} });
        r.ranges[2].copy.reserve(guest::kPhysicalEnd - guest::kPhysicalBase);
        {
            std::lock_guard held(g_blocksLock);
            g_blocksNew.clear();
            for (auto known = g_blocks.begin(); known != g_blocks.end();)
            {
                uint32_t from = 0, size = 0;
                if (kernel::HeapBlockAt(known->first, from, size) && from == known->first && size == known->second)
                {
                    AddBlock(from, size);
                    ++known;
                }
                else known = g_blocks.erase(known);
            }
        }
        r.generation[0] = r.generation[1] = ~0ull;
        r.firstSwap = SwapsParsed();
        r.firstDraw = DrawPackets();
        imagepool::Record(true);
        g_recording.store(true, std::memory_order_release);
        LOGI("stream: recording %u frames into %s from here (%.0f s into the run), with %zu blocks of the"
             " general heap that the graphics chip has been shown",
             r.frames, r.path, Seconds(), r.ranges.size() - 3);
        return true;
    }

    void Finish()
    {
        Recorder& r = g_recorder;
        WriteRecord(kEnd, nullptr, 0);
        g_recording.store(false, std::memory_order_release);
        imagepool::Record(false);
        kernel::OnHeapResolved(nullptr);
        r.stage = Stage::Off;
        if (!r.file) return;
        std::fclose(r.file);
        r.file = nullptr;
        LOGI("stream: recorded %llu frames, %llu draws, in %llu batches: %llu MB of memory as it stood, then"
             " %llu pages changed (%.0f a batch), %llu blocks first shown inside a batch",
             (unsigned long long)(SwapsParsed() - r.firstSwap), (unsigned long long)(DrawPackets() - r.firstDraw),
             (unsigned long long)r.batches, (unsigned long long)(uint64_t(r.firstPages) * kPage >> 20),
             (unsigned long long)(r.pagesWritten - r.firstPages),
             double(r.pagesWritten - r.firstPages) / double(std::max<uint64_t>(r.batches, 1)),
             (unsigned long long)r.lateBlocks);
        crash::RequestExit("the command stream is recorded");
    }

    // ---- replay

    int64_t Tell(std::FILE* file)
    {
#ifdef _WIN32
        return _ftelli64(file);
#else
        return ftello(file);
#endif
    }

    bool Seek(std::FILE* file, int64_t to, int from = SEEK_SET)
    {
#ifdef _WIN32
        return _fseeki64(file, to, from) == 0;
#else
        return fseeko(file, off_t(to), from) == 0;
#endif
    }

    // The consumer's thread's processor time. Windows counts a thread's time
    // in clock ticks of 15.6 ms; its cycles are exact.
    double g_nanosecondsACycle = 0;
    uint64_t ThreadNanoseconds()
    {
#ifdef _WIN32
        ULONG64 cycles = 0;
        QueryThreadCycleTime(GetCurrentThread(), &cycles);
        return uint64_t(double(cycles) * g_nanosecondsACycle);
#elif defined(MW2_SWITCH)
        // Horizon has no clock of a thread's own time; the kernel's count
        // of the thread's ticks is it (platform_switch.cpp).
        uint64_t nanoseconds = 0;
        platform::ThreadTime(platform::ThreadClock(), nanoseconds);
        return nanoseconds;
#else
        timespec cpu{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu);
        return uint64_t(cpu.tv_sec) * 1000000000ull + uint64_t(cpu.tv_nsec);
#endif
    }

    void PrepareClock()
    {
#ifdef _WIN32
        LARGE_INTEGER frequency, from, to;
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&from);
        const uint64_t cyclesFrom = __rdtsc();
        Sleep(100);
        QueryPerformanceCounter(&to);
        const uint64_t cycles = __rdtsc() - cyclesFrom;
        g_nanosecondsACycle = double(to.QuadPart - from.QuadPart) * 1e9 / double(frequency.QuadPart) / double(cycles);
#endif
    }

    void HoldTo(uint32_t processor)
    {
#ifdef _WIN32
        const bool held = SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << processor) != 0;
#elif defined(MW2_SWITCH)
        const bool held = R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, s32(processor), 1u << processor));
#else
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(processor, &set);
        const bool held = sched_setaffinity(0, sizeof set, &set) == 0;
#endif
        LOGI("replay: the consumer %s processor %u", held ? "is held to" : "could not be held to", processor);
    }

    // Guest memory as the file has it. Through the watch, as the runtime's
    // own large writes go: the pages are the title's writes of the recorded
    // run, and a reader that keeps a copy has to hear of them.
    void Put(uint32_t address, const uint8_t* bytes, uint32_t size)
    {
        gpu::watch::WillWrite(address, size);
        if (bytes) std::memcpy(guest::Base() + address, bytes, size);
        else std::memset(guest::Base() + address, 0, size);
    }
}

void gpu::stream::BeforeBatch(uint32_t base, uint32_t readIndex, uint32_t mask, uint32_t dwords, bool idled)
{
    if constexpr (!diag::kOn) return;
    Recorder& r = g_recorder;
    if (r.stage == Stage::Off) return;
    if (r.stage == Stage::Unasked)
    {
        r.path = diag::Text("MW2_RECORD_STREAM");
#if defined(MW2_SWITCH) && !defined(MW2_SWITCH2)
        // Not on the Switch: the recorder keeps a second copy of the memory
        // it follows, the title's physical bank among it at 512 MB reserved
        // in one piece (Begin), and the console's heap has 64 MB as its
        // largest. A stream is a PC's or a phone's to record. (The Switch
        // 2's heap is another, and its build is as it was.)
        if (r.path)
        {
            LOGW("stream: MW2_RECORD_STREAM is refused on the Switch: the recorder keeps a second copy of the memory"
                 " it follows, 512 MB of it in one piece, and the console's heap has no such piece. Nothing is"
                 " recorded; a PC's or a phone's build records a stream");
            r.path = nullptr;
        }
#endif
        r.stage = r.path ? Stage::Waiting : Stage::Off;
        if (!r.path) return;
        r.after = diag::Real("MW2_RECORD_STREAM_AFTER", 60.0);
        r.frames = uint32_t(std::max<uint64_t>(diag::Number("MW2_RECORD_STREAM_FRAMES", 120), 1));
        kernel::OnHeapResolved(Resolved);
        LOGI("stream: %u frames will be recorded into %s from %.0f s into the run", r.frames, r.path, r.after);
    }
    bool first = false;
    if (r.stage == Stage::Waiting)
    {
        // From a frame's edge, or near it: the batch after one with a swap.
        if (Seconds() < r.after || !r.swapInLast) return;
        if (!Begin())
        {
            r.stage = Stage::Off;
            return;
        }
        r.stage = Stage::On;
        first = true;
    }

    WriteHeap(0);
    WriteHeap(1);
    {
        std::lock_guard held(g_blocksLock);
        for (const uint32_t from : g_blocksNew)
            if (const auto known = g_blocks.find(from); known != g_blocks.end()) AddBlock(from, known->second);
        g_blocksNew.clear();
    }
    // The bank as far as the title has allocated it: what this batch reads
    // of it was allocated before the batch was handed over.
    r.ranges[2].bytes = (kernel::PhysicalHighWater() - guest::kPhysicalBase + kPage - 1) & ~(kPage - 1);
    for (Range& range : r.ranges) Look(range);
    if (first)
    {
        r.firstPages = r.pagesWritten;
        WriteRecord(kStart, nullptr, 0);
    }
    r.copies.clear();
    imagepool::TakeAsked(r.copies, SwapsParsed());
    for (const imagepool::AskedCopy& copy : r.copies) WriteRecord(kCopy, &copy, sizeof copy);
    r.batch = { base, readIndex, mask, dwords, idled ? 1u : 0u };
    t_inRecordedBatch = true;
}

void gpu::stream::AfterBatch()
{
    if constexpr (!diag::kOn) return;
    Recorder& r = g_recorder;
    if (r.stage == Stage::Off || r.stage == Stage::Unasked) return;
    const uint64_t swaps = SwapsParsed();
    const bool swapped = swaps != r.swapsBefore;
    r.swapsBefore = swaps;
    if (r.stage == Stage::Waiting)
    {
        r.swapInLast = swapped;
        return;
    }
    t_inRecordedBatch = false;
    WriteRecord(kBatch, &r.batch, sizeof r.batch);
    r.batches++;
    if (!r.file || (swapped && swaps - r.firstSwap >= r.frames)) Finish();
}

const char* gpu::stream::ReplayFile()
{
    static const char* const path = diag::Text("MW2_REPLAY_STREAM");
    return path;
}

void gpu::stream::Replay()
{
    const char* path = ReplayFile();
    std::FILE* file = std::fopen(path, "rb");
    Header header{};
    if (!file || std::fread(&header, sizeof header, 1, file) != 1 ||
        std::memcmp(header.magic, kMagic, sizeof kMagic) != 0)
    {
        LOGE("replay: %s is not a recorded command stream", path);
        if (file) std::fclose(file);
        return;
    }
    if (header.entryPoint != T_ENTRY_POINT || header.heapBase != guest::kHeapBase ||
        header.imageBytes != uint32_t(PPC_IMAGE_SIZE))
    {
        LOGE("replay: %s was recorded from another executable (entry point %08X, this one's is %08X)", path,
             header.entryPoint, uint32_t(T_ENTRY_POINT));
        std::fclose(file);
        return;
    }
    std::setvbuf(file, nullptr, _IOFBF, 4u << 20);
    const uint32_t passes = uint32_t(std::max<uint64_t>(diag::Number("MW2_REPLAY_PASSES", 3), 1));
    if (diag::Text("MW2_REPLAY_CPU")) HoldTo(uint32_t(diag::Number("MW2_REPLAY_CPU")));
    PrepareClock();
    LOGI("replay: %s, %u frames recorded, %u times over", path, header.frames, passes);
    SetReplaying(true);

    // Where the file has each page as it stood at the recording's first
    // moment (1: it held nothing, 0: the file has not got it), and which
    // pages a pass has written since: those go back before the next pass,
    // and no others, so what the title never wrote is never written here
    // either and stays as the renderer has it.
    std::vector<int64_t> stood(kGuestPages, 0);
    std::vector<uint8_t> written(kGuestPages, 0);
    std::vector<uint8_t> body;
    double best[2] = { 0, 0 };
    bool whole = true;

    for (uint32_t pass = 1; pass <= passes && whole && Running(); pass++)
    {
        whole = Seek(file, int64_t(sizeof header));
        bool started = false, ended = false;
        uint64_t processor = 0, wall = 0, batches = 0;
        const uint64_t firstSwap = SwapsParsed(), firstDraw = DrawPackets();
        while (whole && !ended && Running())
        {
            RecordHead head{};
            if (std::fread(&head, sizeof head, 1, file) != 1)
            {
                whole = false;
                break;
            }
            const int64_t bodyAt = Tell(file);
            // A run of pages before the recording's first moment, after the
            // first pass: only what was written since goes back (below).
            if ((head.kind == kPages || head.kind == kZeroPages) && !started && pass > 1)
            {
                whole = Seek(file, head.bytes, SEEK_CUR);
                continue;
            }
            body.resize(head.bytes);
            if (head.bytes && std::fread(body.data(), 1, head.bytes, file) != head.bytes)
            {
                whole = false;
                break;
            }
            switch (head.kind)
            {
            case kProcessor:
                whole = RestoreProcessor(body.data(), body.size());
                break;
            case kHeap:
            {
                HeapHead heap{};
                if (body.size() < sizeof heap) { whole = false; break; }
                std::memcpy(&heap, body.data(), sizeof heap);
                kernel::HeapBlocks blocks;
                blocks.top = heap.top;
                blocks.live.resize(heap.blocks);
                if (body.size() != sizeof heap + size_t(heap.blocks) * sizeof blocks.live[0] || heap.heap > 1)
                {
                    whole = false;
                    break;
                }
                if (heap.blocks)
                    std::memcpy(static_cast<void*>(blocks.live.data()), body.data() + sizeof heap,
                                body.size() - sizeof heap);
                kernel::InstallLiveBlocks(heap.heap, blocks);
                break;
            }
            case kPages:
            case kZeroPages:
            {
                PagesHead pages{};
                const bool zero = head.kind == kZeroPages;
                if (body.size() < sizeof pages) { whole = false; break; }
                std::memcpy(&pages, body.data(), sizeof pages);
                if ((pages.address & (kPage - 1)) || !pages.pages ||
                    uint64_t(pages.address) + uint64_t(pages.pages) * kPage > (1ull << 32) ||
                    body.size() != sizeof pages + (zero ? 0 : size_t(pages.pages) * kPage))
                {
                    whole = false;
                    break;
                }
                for (uint32_t page = 0; page < pages.pages; page++)
                {
                    const uint32_t index = pages.address / kPage + page;
                    if (started) written[index] = 1;
                    else stood[index] = zero ? 1 : bodyAt + int64_t(sizeof pages) + int64_t(page) * kPage;
                }
                Put(pages.address, zero ? nullptr : body.data() + sizeof pages, pages.pages * kPage);
                break;
            }
            case kStart:
                started = true;
                if (pass > 1)
                {
                    const int64_t back = Tell(file);
                    uint8_t page[kPage];
                    for (uint32_t index = 0; index < kGuestPages && whole; index++)
                    {
                        if (!written[index]) continue;
                        written[index] = 0;
                        const bool kept = stood[index] > 1;
                        if (kept) whole = Seek(file, stood[index]) && std::fread(page, 1, kPage, file) == kPage;
                        if (whole) Put(index * kPage, kept ? page : nullptr, kPage);
                    }
                    whole = whole && Seek(file, back);
                }
                break;
            case kCopy:
            {
                imagepool::AskedCopy copy{};
                if (body.size() != sizeof copy) { whole = false; break; }
                std::memcpy(&copy, body.data(), sizeof copy);
                imagepool::Queue(copy, SwapsParsed());
                break;
            }
            case kBatch:
            {
                BatchBody batch{};
                if (body.size() != sizeof batch || !started) { whole = false; break; }
                std::memcpy(&batch, body.data(), sizeof batch);
                if (batch.idled) vk::renderer::Idle();
                DeliverOcclusionQueries();
                const auto wallFrom = std::chrono::steady_clock::now();
                const uint64_t from = ThreadNanoseconds();
                ExecuteRing(batch.base, batch.readIndex, batch.mask, batch.dwords);
                processor += ThreadNanoseconds() - from;
                wall += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - wallFrom).count());
                batches++;
                break;
            }
            case kEnd:
                ended = true;
                break;
            default:
                whole = false;
                break;
            }
        }
        const uint64_t frames = SwapsParsed() - firstSwap, draws = DrawPackets() - firstDraw;
        if (!ended)
        {
            if (!whole) LOGE("replay: %s ends early or is damaged, in pass %u", path, pass);
            break;
        }
        const double perFrame = double(processor) / 1e6 / double(std::max<uint64_t>(frames, 1));
        const double perDraw = double(processor) / 1e3 / double(std::max<uint64_t>(draws, 1));
        LOGI("replay: pass %u of %u: %llu frames, %llu draws, %llu batches; the consumer's thread was %.1f ms"
             " in the stream, %.3f ms a frame and %.4f us a draw (%.1f ms by the wall clock)",
             pass, passes, (unsigned long long)frames, (unsigned long long)draws, (unsigned long long)batches,
             double(processor) / 1e6, perFrame, perDraw, double(wall) / 1e6);
        if (pass > 1 && (best[0] == 0 || perDraw < best[1]))
        {
            best[0] = perFrame;
            best[1] = perDraw;
        }
    }
    if (best[0] > 0)
        LOGI("replay: the least of the passes after the first: %.3f ms a frame, %.4f us a draw", best[0], best[1]);
    SetReplaying(false);
    std::fclose(file);
}
