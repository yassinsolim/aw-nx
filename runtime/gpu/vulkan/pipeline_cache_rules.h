#pragma once
// Whether the driver's pipeline cache is kept between runs, and whether a
// blob read back from disk may be handed to the driver at all. The rules
// alone, with no device and no driver in them (tests/pipeline_cache_test.cpp);
// pipeline.cpp applies them.
//
// A Mali's cache was not kept from October 2026 on, on a word: "known driver
// deadlocks" (6089570, 371b5ef, 635e298). What 6089570 fixed was a hang at
// 97% of the boot compile on one Mali-G68 MC4 (a Dimensity 920 kind of chip),
// and the one change took away both the cache and the lock every pipeline
// creation then waited on, with no log saying which of the two hung and no
// driver version recorded. The cache within a run came back the same day
// (635e298) and has worked on Malis since -- a Galaxy A35's log has pipelines
// found "out of the pipeline cache" -- while reading it back from disk stayed
// off without a log of it ever failing. None has turned up since: no report,
// in the repository or in an issue, shows a reloaded cache crashing a Mali or
// being refused by one. Arm's own guidance is to save the cache and load it
// on the next run. A Mali's pipelineCacheUUID changes with every driver
// release (vulkan.gpuinfo.org: Mali-G57 MC2 under r26, r32, r38, r48, r49,
// r54 and r56 has seven), so the driver itself can tell its own blobs.
//
// So a Mali's cache is kept from r38 on, the release the phones reporting
// today run (a Galaxy A35's Mali-G68, r38p1), and not under older ones: the
// Mali-G68 MC4s on vulkan.gpuinfo.org run r26, r32 or r49, which of them hung
// is not known, and the releases before r38 are the ones nothing has been
// tried on since. MW2_PERSIST_PIPELINE_CACHE says otherwise either way: 1
// keeps it under any release, 0 under none.
//
// What is read back is checked before the driver sees it, since a driver need
// not survive a blob it did not write (Roblox's account of shipping Vulkan on
// Android: some read it with memcpy and pointer casts): the runtime's own
// header (pipeline.cpp, ReadCacheFile) names the device, the driver's version
// and its pipelineCacheUUID, and the driver's header at the start of the
// blob, VkPipelineCacheHeaderVersionOne, has to agree with them as well.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace vk::pipeline::cache_rules
{
    constexpr uint32_t kArm = 0x13B5;
    // The first Mali driver release whose cache is kept unasked.
    constexpr uint32_t kFirstKeptMaliRelease = 38;

    // A Mali's driverVersion is VK_MAKE_VERSION(release, patch, 0): r38p1 is
    // 38.1.0.
    constexpr uint32_t MaliRelease(uint32_t driverVersion) { return driverVersion >> 22; }

    struct Keep
    {
        bool keep = true;
        // For the log: why, in a few words.
        const char* why = "";
    };

    // `mali`: an Arm GPU under the runtime that reads the switch (Android).
    // `asked`: MW2_PERSIST_PIPELINE_CACHE as set, null where it is not.
    inline Keep KeepAcrossRuns(bool mali, uint32_t driverVersion, const char* asked)
    {
        if (!mali) return { true, "not a Mali" };
        if (asked && asked[0] == '0' && asked[1] == 0) return { false, "MW2_PERSIST_PIPELINE_CACHE=0" };
        if (asked) return { true, "MW2_PERSIST_PIPELINE_CACHE=1" };
        if (MaliRelease(driverVersion) >= kFirstKeptMaliRelease) return { true, "a Mali driver from r38 on" };
        return { false, "a Mali driver older than r38" };
    }

    // VkPipelineCacheHeaderVersionOne, as the specification lays it out:
    // headerSize, headerVersion, vendorID, deviceID, pipelineCacheUUID.
    constexpr size_t kDriverHeaderBytes = 32;
    constexpr uint32_t kHeaderVersionOne = 1;   // VK_PIPELINE_CACHE_HEADER_VERSION_ONE
    constexpr size_t kUuidBytes = 16;           // VK_UUID_SIZE

    // Null where the blob starts with this device's header; otherwise what
    // is wrong with it, for the log.
    inline const char* DriverHeaderProblem(const uint8_t* data, size_t size, uint32_t vendorID, uint32_t deviceID,
                                           const uint8_t* uuid)
    {
        if (!data || size < kDriverHeaderBytes) return "shorter than the driver's header";
        uint32_t words[4];
        std::memcpy(words, data, sizeof words);
        const uint32_t headerSize = words[0], headerVersion = words[1];
        if (headerSize < kDriverHeaderBytes || headerSize > size) return "the driver's header gives a size it cannot have";
        if (headerVersion != kHeaderVersionOne) return "the driver's header is not version one";
        if (words[2] != vendorID || words[3] != deviceID) return "the driver's header names another device";
        if (std::memcmp(data + 16, uuid, kUuidBytes) != 0) return "the driver's header names another pipelineCacheUUID";
        return nullptr;
    }

    // Mesa's blob, the Switch's NVK's (src/vulkan/runtime/vk_pipeline_cache.c:
    // vk_pipeline_cache_load, vk_common_GetPipelineCacheData; src/util/blob.c):
    // the driver's header, a uint32 count, then each object as an int32 type,
    // a uint32 key size and data size, the key, and the data. Every uint32 is
    // read and written at a multiple of 4 from the blob's start and the data
    // at a multiple of 8, zeros before them where the bytes before end short
    // of one. Mesa copies every object it loads into an allocation of its
    // own, so a blob handed over whole is in the heap twice while it loads.
    constexpr size_t kMesaWordAlign = 4;    // blob_read_uint32 / blob_write_uint32
    constexpr size_t kMesaAlign = 8;        // VK_PIPELINE_CACHE_BLOB_ALIGN
    constexpr size_t kMesaCountBytes = 4;
    constexpr size_t kMesaObjectHeadBytes = 12;

    struct Streamed
    {
        uint64_t objects = 0, chunks = 0;
        // Every object the count names was read.
        bool whole = false;
    };

    // StreamMesaBlob's `read` over a source read a large block at a time,
    // `block(void* to, size_t bytes)` giving how many it read (0 at the end):
    // the blob's objects are four small reads each, and a read of the
    // console's SD card costs about as much small as large (7,203 objects
    // read straight from the file took 5.4 s for 32 MB). A read as large as
    // the buffer goes straight through.
    template <class Block>
    class BufferedReader
    {
    public:
        BufferedReader(Block block, size_t bytes) : m_block(std::move(block)), m_buffer(bytes ? bytes : 1) {}

        bool operator()(void* to, size_t bytes)
        {
            uint8_t* out = static_cast<uint8_t*>(to);
            while (bytes)
            {
                if (m_at == m_have)
                {
                    if (bytes >= m_buffer.size()) return Fill(out, bytes);
                    m_at = 0;
                    m_have = m_block(static_cast<void*>(m_buffer.data()), m_buffer.size());
                    if (!m_have) return false;
                }
                const size_t take = bytes < m_have - m_at ? bytes : m_have - m_at;
                std::memcpy(out, m_buffer.data() + m_at, take);
                m_at += take;
                out += take;
                bytes -= take;
            }
            return true;
        }

    private:
        // Straight into `out`, however many block reads it takes.
        bool Fill(uint8_t* out, size_t bytes)
        {
            while (bytes)
            {
                const size_t got = m_block(static_cast<void*>(out), bytes);
                if (!got) return false;
                out += got;
                bytes -= got;
            }
            return true;
        }

        Block m_block;
        std::vector<uint8_t> m_buffer;
        size_t m_at = 0, m_have = 0;
    };

    // A Mesa blob of `size` bytes, read in order by `read(void* to, size_t
    // bytes)` (false past its end; true for no bytes), handed to `take(const
    // uint8_t*, size_t)` as blobs of their own: the same header, a count, and
    // whole objects laid out for where they now are, about `chunkBytes` each
    // (an object larger than that alone). The chunk's buffer is the same one
    // each time. Where the blob ends inside an object, the objects before it
    // are still taken, as Mesa's own load does.
    template <class Read, class Take>
    Streamed StreamMesaBlob(size_t size, size_t chunkBytes, Read&& read, Take&& take)
    {
        Streamed out;
        constexpr size_t kPrefix = kDriverHeaderBytes + kMesaCountBytes;
        uint8_t prefix[kPrefix];
        if (size < kPrefix || !read(prefix, kPrefix)) return out;
        uint32_t count = 0;
        std::memcpy(&count, prefix + kDriverHeaderBytes, kMesaCountBytes);

        std::vector<uint8_t> chunk(prefix, prefix + kPrefix);
        chunk.reserve(chunkBytes < size ? chunkBytes : size);
        uint32_t inChunk = 0;
        const auto flush = [&] {
            if (!inChunk) return;
            std::memcpy(chunk.data() + kDriverHeaderBytes, &inChunk, kMesaCountBytes);
            take(static_cast<const uint8_t*>(chunk.data()), chunk.size());
            out.chunks++;
            chunk.resize(kPrefix);
            inChunk = 0;
        };
        const auto padTo = [](size_t at, size_t align) { return (align - at % align) % align; };

        size_t at = kPrefix;   // in the blob read
        uint32_t i = 0;
        for (; i < count; i++)
        {
            uint8_t skipped[kMesaAlign];
            const size_t headPad = padTo(at, kMesaWordAlign);
            uint8_t head[kMesaObjectHeadBytes];
            if (size - at < headPad + sizeof head || !read(skipped, headPad) || !read(head, sizeof head)) break;
            at += headPad + sizeof head;
            uint32_t keySize = 0, dataSize = 0;
            std::memcpy(&keySize, head + 4, 4);
            std::memcpy(&dataSize, head + 8, 4);
            if (keySize > size - at) break;
            const size_t pad = padTo(at + keySize, kMesaAlign);
            if (pad > size - at - keySize || dataSize > size - at - keySize - pad) break;

            const size_t laidOut =
                (kMesaWordAlign - 1) + sizeof head + keySize + (kMesaAlign - 1) + dataSize;
            if (inChunk && chunk.size() + laidOut > chunkBytes) flush();
            const size_t start = chunk.size();
            const size_t headAt = start + padTo(start, kMesaWordAlign);
            const size_t keyAt = headAt + sizeof head;
            const size_t dataAt = keyAt + keySize + padTo(keyAt + keySize, kMesaAlign);
            chunk.resize(dataAt + dataSize);
            std::memset(chunk.data() + start, 0, headAt - start);
            std::memcpy(chunk.data() + headAt, head, sizeof head);
            std::memset(chunk.data() + keyAt + keySize, 0, dataAt - keyAt - keySize);
            if (!read(chunk.data() + keyAt, keySize) || !read(skipped, pad) ||
                !read(chunk.data() + dataAt, dataSize))
            {
                chunk.resize(start);
                break;
            }
            at += keySize + pad + dataSize;
            inChunk++;
            out.objects++;
        }
        flush();
        out.whole = i == count;
        return out;
    }

    // The Switch's close from the HOME menu. The system ends the process 15
    // seconds after it asked, and a cache half written by then is no cache
    // (its `.partial` stays, the file is as it was) and takes the end
    // reports and the clean exit with it: the HOME menu then reports an
    // error. So the cache is written only if that leaves the rest of the
    // close its time: `bytes` begun `elapsedMs` after the request. The card
    // took 2.0 s for 105 MB and 3.1 s for 178 MB (2 Dec 2026, 52 to 57 MB a
    // second); a write is counted at 32. What is not written is what was
    // compiled since the file last was, which the next start builds again
    // from the list in shaders.bin.
    constexpr uint64_t kCloseAllowedMs = 15000;
    constexpr uint64_t kCloseKeptMs = 3000;          // the end reports, exit.txt, the exit itself
    constexpr uint64_t kCardBytesAMs = 32 * 1024;    // 32 MB a second
    constexpr bool WriteFitsTheClose(uint64_t bytes, uint64_t elapsedMs)
    {
        return elapsedMs + bytes / kCardBytesAMs + kCloseKeptMs <= kCloseAllowedMs;
    }
}
