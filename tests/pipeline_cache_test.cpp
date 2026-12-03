// Whether the driver's pipeline cache is kept between runs and whether a blob
// read back may reach the driver (runtime/gpu/vulkan/pipeline_cache_rules.h),
// with no device: no Mali phone is here, so the rule is held to the driver
// versions the reporting phones show (a Galaxy A35: Mali-G68, r38p1, 38.1.0).
//
//   * Every GPU but a Mali keeps it, whatever MW2_PERSIST_PIPELINE_CACHE says.
//   * A Mali keeps it from r38 on and not before; 1 keeps it under any
//     release, 0 under none, and anything else set counts as 1 (env::Flag).
//   * A blob whose driver header (VkPipelineCacheHeaderVersionOne) is short,
//     gives a size it cannot have, is not version one, or names another
//     vendor, device or pipelineCacheUUID is set aside before the driver sees
//     it; one that names this device is not.
//   * A Mesa blob streamed in pieces (StreamMesaBlob) gives pieces that each
//     load as Mesa loads a blob, holding every object as it was; a blob cut
//     short or naming a size past its end gives the objects before that.
//   * At the Switch's close from the HOME menu the cache is written when the
//     card can be done with 3 s of the system's 15 left (WriteFitsTheClose):
//     the caches the console has shown fit from any close seen, one of 400 MB
//     does not, and a close that is already late writes nothing.
#include "gpu/vulkan/pipeline_cache_rules.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
    namespace rules = vk::pipeline::cache_rules;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    // VK_MAKE_VERSION, as a Mali's driverVersion is made.
    constexpr uint32_t Version(uint32_t release, uint32_t patch) { return (release << 22) | (patch << 12); }

    constexpr uint32_t kVendor = 0x13B5, kDevice = 0x92041010;   // the Galaxy A35's Mali-G68
    const uint8_t kUuid[16] = { 0x16, 0x4F, 0xE9, 0xDB, 0x6E, 0xFE, 0x7B, 0x8B,
                                0x7B, 0x93, 0x95, 0x04, 0x5D, 0x54, 0xEE, 0x21 };

    void Put(std::vector<uint8_t>& blob, size_t at, uint32_t value) { std::memcpy(blob.data() + at, &value, 4); }

    // A blob as the driver writes it: its header, then `payload` bytes.
    std::vector<uint8_t> Blob(size_t payload = 64)
    {
        std::vector<uint8_t> blob(rules::kDriverHeaderBytes + payload, 0xAB);
        Put(blob, 0, uint32_t(rules::kDriverHeaderBytes));
        Put(blob, 4, rules::kHeaderVersionOne);
        Put(blob, 8, kVendor);
        Put(blob, 12, kDevice);
        std::memcpy(blob.data() + 16, kUuid, sizeof kUuid);
        return blob;
    }

    bool Accepted(const std::vector<uint8_t>& blob)
    {
        return rules::DriverHeaderProblem(blob.data(), blob.size(), kVendor, kDevice, kUuid) == nullptr;
    }

    void KeepRule()
    {
        // Not a Mali: always, and the switch is not read.
        for (const char* asked : { (const char*)nullptr, "0", "1" })
            Check(rules::KeepAcrossRuns(false, Version(1, 0), asked).keep,
                  std::string("a GPU that is not a Mali keeps its cache with the switch ") + (asked ? asked : "unset"));

        // A Mali, unasked, by its release.
        Check(rules::MaliRelease(Version(38, 1)) == 38, "38.1.0 is r38");
        Check(rules::MaliRelease(Version(54, 1)) == 54, "54.1.0 is r54");
        const struct { uint32_t release, patch; bool kept; } releases[] = {
            { 26, 0, false }, { 26, 2, false }, { 32, 1, false }, { 37, 9, false },
            { 38, 0, true }, { 38, 1, true }, { 49, 1, true }, { 54, 1, true }, { 56, 0, true },
        };
        for (const auto& r : releases)
        {
            const rules::Keep keep = rules::KeepAcrossRuns(true, Version(r.release, r.patch), nullptr);
            Check(keep.keep == r.kept, "a Mali under r" + std::to_string(r.release) + "p" + std::to_string(r.patch) +
                                           (r.kept ? " keeps" : " does not keep") + " its cache unasked");
            Check(keep.why && keep.why[0], "the decision says why");
        }

        // The switch, either way.
        Check(rules::KeepAcrossRuns(true, Version(32, 1), "1").keep, "MW2_PERSIST_PIPELINE_CACHE=1 keeps it under r32");
        Check(rules::KeepAcrossRuns(true, Version(26, 0), "yes").keep, "any value but 0 counts as 1, as env::Flag reads it");
        Check(!rules::KeepAcrossRuns(true, Version(38, 1), "0").keep, "MW2_PERSIST_PIPELINE_CACHE=0 refuses it under r38");
        Check(!rules::KeepAcrossRuns(true, Version(54, 1), "0").keep, "MW2_PERSIST_PIPELINE_CACHE=0 refuses it under r54");
        Check(rules::KeepAcrossRuns(true, Version(38, 1), "00").keep, "only a lone 0 refuses it");
    }

    void DriverHeader()
    {
        Check(Accepted(Blob()), "this device's blob reaches the driver");
        Check(Accepted(Blob(0)), "a blob of its header alone reaches the driver");

        Check(rules::DriverHeaderProblem(nullptr, 0, kVendor, kDevice, kUuid) != nullptr, "no blob is set aside");
        std::vector<uint8_t> blob = Blob();
        Check(rules::DriverHeaderProblem(blob.data(), rules::kDriverHeaderBytes - 1, kVendor, kDevice, kUuid) != nullptr,
              "a blob shorter than the driver's header is set aside");

        blob = Blob();
        Put(blob, 0, 16);
        Check(!Accepted(blob), "a header size under 32 is set aside");
        blob = Blob(8);
        Put(blob, 0, uint32_t(blob.size() + 1));
        Check(!Accepted(blob), "a header size past the blob's end is set aside");
        blob = Blob(8);
        Put(blob, 0, uint32_t(blob.size()));
        Check(Accepted(blob), "a longer header that fits is taken");
        blob = Blob();
        Put(blob, 0, 0);
        Check(!Accepted(blob), "a zero-filled header is set aside");
        Check(!Accepted(std::vector<uint8_t>(4096, 0)), "a zero-filled file is set aside");

        blob = Blob();
        Put(blob, 4, 2);
        Check(!Accepted(blob), "a header that is not version one is set aside");
        blob = Blob();
        Put(blob, 8, 0x5143);
        Check(!Accepted(blob), "another vendor's blob is set aside");
        blob = Blob();
        Put(blob, 12, 0x92020010);
        Check(!Accepted(blob), "another device's blob is set aside");
        for (size_t at = 16; at < 32; at++)
        {
            blob = Blob();
            blob[at] ^= 1;
            Check(!Accepted(blob), "a blob whose UUID differs at byte " + std::to_string(at) + " is set aside");
        }
    }

    // One of Mesa's cache objects (vk_pipeline_cache.c).
    struct Object
    {
        int32_t type = 0;
        std::vector<uint8_t> key, data;
        bool operator==(const Object&) const = default;
    };

    void Append(std::vector<uint8_t>& blob, const void* bytes, size_t size)
    {
        const uint8_t* from = static_cast<const uint8_t*>(bytes);
        blob.insert(blob.end(), from, from + size);
    }

    // As vk_common_GetPipelineCacheData writes them (src/util/blob.c): the
    // header, the count, then each object, its three words at a multiple of 4
    // (blob_write_uint32 aligns) and its data at a multiple of 8 from the
    // blob's start. `heads`: where each object's words are.
    std::vector<uint8_t> MesaBlob(const std::vector<Object>& objects, std::vector<size_t>* heads = nullptr)
    {
        std::vector<uint8_t> blob = Blob(0);
        const uint32_t count = uint32_t(objects.size());
        Append(blob, &count, 4);
        for (const Object& object : objects)
        {
            blob.resize((blob.size() + 3) & ~size_t(3), 0);
            if (heads) heads->push_back(blob.size());
            const uint32_t words[3] = { uint32_t(object.type), uint32_t(object.key.size()),
                                        uint32_t(object.data.size()) };
            Append(blob, words, sizeof words);
            Append(blob, object.key.data(), object.key.size());
            blob.resize((blob.size() + 7) & ~size_t(7), 0);
            Append(blob, object.data.data(), object.data.size());
        }
        return blob;
    }

    // As vk_pipeline_cache_load reads one (blob_read_uint32 aligns to 4):
    // false where the header differs from this device's or the blob is
    // overrun.
    bool MesaLoad(const uint8_t* blob, size_t size, std::vector<Object>& out)
    {
        if (size < 36 || std::memcmp(blob, Blob(0).data(), 32) != 0) return false;
        uint32_t count = 0;
        std::memcpy(&count, blob + 32, 4);
        size_t at = 36;
        for (uint32_t i = 0; i < count; i++)
        {
            at = (at + 3) & ~size_t(3);
            if (at > size || size - at < 12) return false;
            uint32_t words[3];
            std::memcpy(words, blob + at, 12);
            at += 12;
            Object object;
            object.type = int32_t(words[0]);
            if (size - at < words[1]) return false;
            object.key.assign(blob + at, blob + at + words[1]);
            at = (at + words[1] + 7) & ~size_t(7);
            if (at > size || size - at < words[2]) return false;
            object.data.assign(blob + at, blob + at + words[2]);
            at += words[2];
            out.push_back(std::move(object));
        }
        return at == size;
    }

    struct Stream
    {
        rules::Streamed streamed;
        std::vector<Object> loaded;
        size_t largest = 0;
        bool piecesLoad = true;
    };

    // `blob` streamed in pieces of about `chunkBytes`, each loaded as Mesa
    // would; `size` is what the file says the blob is.
    Stream StreamOf(const std::vector<uint8_t>& blob, size_t chunkBytes, size_t size)
    {
        Stream out;
        size_t at = 0;
        out.streamed = rules::StreamMesaBlob(
            size, chunkBytes,
            [&](void* to, size_t n) {
                if (n > blob.size() - at) return false;
                if (n) std::memcpy(to, blob.data() + at, n);
                at += n;
                return true;
            },
            [&](const uint8_t* piece, size_t pieceSize) {
                out.largest = std::max(out.largest, pieceSize);
                out.piecesLoad = MesaLoad(piece, pieceSize, out.loaded) && out.piecesLoad;
            });
        return out;
    }

    void MesaStream()
    {
        // Keys and data of every length up to past the alignment, some empty,
        // and one object larger than a piece.
        std::vector<Object> objects;
        for (uint32_t i = 0; i < 40; i++)
        {
            Object object;
            object.type = int32_t(i % 3) - 1;
            object.key.assign(i % 23, uint8_t(i));
            object.data.assign((i * 37) % 101, uint8_t(0x80 | i));
            objects.push_back(object);
        }
        objects[17].data.assign(5000, 0x5A);
        std::vector<size_t> heads;
        const std::vector<uint8_t> blob = MesaBlob(objects, &heads);
        std::vector<Object> whole;
        Check(MesaLoad(blob.data(), blob.size(), whole) && whole == objects, "the test's blob loads as written");
        size_t padded = 0, offEight = 0;
        for (size_t i = 1; i < heads.size(); i++)
        {
            padded += (objects[i - 1].data.size() % 4) != 0;
            offEight += heads[i] % 8 != 0;
        }
        Check(padded > 5 && offEight > 5, "the test's objects have zeros before their words and words off a multiple of 8");

        for (const size_t chunkBytes : { size_t(1), size_t(256), size_t(1000), size_t(4) << 20 })
        {
            const Stream s = StreamOf(blob, chunkBytes, blob.size());
            const std::string in = " (pieces of " + std::to_string(chunkBytes) + " bytes)";
            Check(s.streamed.whole, "the whole blob is read" + in);
            Check(s.piecesLoad, "every piece loads as a blob of its own" + in);
            Check(s.loaded == objects, "the pieces hold every object, in order, as it was" + in);
            Check(s.streamed.objects == objects.size(), "every object is counted" + in);
            if (chunkBytes >= blob.size()) Check(s.streamed.chunks == 1, "a blob under a piece is one piece" + in);
            if (chunkBytes == 256)
                Check(s.largest < 256 || s.largest >= 5000, "a piece outgrows its size only for an object larger" + in);
        }

        // Cut inside the last object: the ones before it are taken.
        std::vector<uint8_t> cut(blob.begin(), blob.end() - 1);
        Stream s = StreamOf(cut, 256, cut.size());
        Check(!s.streamed.whole && s.loaded.size() == objects.size() - 1 && s.piecesLoad,
              "a blob cut inside its last object gives the objects before it");
        // A file that says it is longer than what can be read.
        s = StreamOf(cut, 256, blob.size());
        Check(!s.streamed.whole && s.loaded.size() == objects.size() - 1, "a read that comes up short stops there");

        // A data size past the blob's end is not read or allocated.
        std::vector<size_t> lyingHeads;
        std::vector<uint8_t> lying = MesaBlob({ objects[0], objects[1] }, &lyingHeads);
        Put(lying, lyingHeads[1] + 8, 0xFFFFFFF0u);
        s = StreamOf(lying, 256, lying.size());
        Check(!s.streamed.whole && s.loaded.size() == 1 && s.largest < 256,
              "an object whose data runs past the blob's end stops the read");

        s = StreamOf(MesaBlob({}), 256, MesaBlob({}).size());
        Check(s.streamed.whole && s.streamed.chunks == 0, "a blob of no objects is no pieces");
        s = StreamOf(Blob(0), 256, rules::kDriverHeaderBytes);
        Check(!s.streamed.whole && s.streamed.chunks == 0, "a blob of the header alone is nothing");

        // Through BufferedReader over a source that gives at most `most`
        // bytes a call, with buffers smaller and larger than the objects.
        for (const size_t buffer : { size_t(1), size_t(7), size_t(64), size_t(4096), size_t(1) << 20 })
            for (const size_t most : { size_t(1), size_t(5), size_t(1) << 30 })
            {
                size_t at = 0;
                rules::BufferedReader reader(
                    [&](void* to, size_t n) {
                        const size_t k = std::min({ n, most, blob.size() - at });
                        std::memcpy(to, blob.data() + at, k);
                        at += k;
                        return k;
                    },
                    buffer);
                std::vector<Object> loaded;
                bool piecesLoad = true;
                const rules::Streamed r = rules::StreamMesaBlob(blob.size(), 1000, reader, [&](const uint8_t* p, size_t n) {
                    piecesLoad = MesaLoad(p, n, loaded) && piecesLoad;
                });
                Check(r.whole && piecesLoad && loaded == objects,
                      "buffered reads of " + std::to_string(buffer) + " bytes from a source giving " +
                          std::to_string(most) + " a call give every object");
            }
    }

    void CloseRule()
    {
        constexpr uint64_t kMB = 1u << 20;
        // The closes of 2 Dec 2026 came to the write 2.4 to 4.5 s after the
        // request (the teardown that is gone since is not in that), with 105
        // to 178 MB to write.
        for (const uint64_t megabytes : { 105u, 120u, 157u, 178u })
            for (const uint64_t elapsed : { 0u, 600u, 2400u, 4500u })
                Check(rules::WriteFitsTheClose(megabytes * kMB, elapsed),
                      std::to_string(megabytes) + " MB, " + std::to_string(elapsed) + " ms after the request, is written");
        // 178 MB counts as 5.7 s at 32 MB a second: with 3 s kept, it has to
        // begin within 6.3 s.
        Check(rules::WriteFitsTheClose(178 * kMB, 6300), "178 MB begun 6.3 s after the request is written");
        Check(!rules::WriteFitsTheClose(178 * kMB, 6400), "178 MB begun 6.4 s after the request is not");
        Check(!rules::WriteFitsTheClose(400 * kMB, 0), "400 MB is not written at a close");
        Check(rules::WriteFitsTheClose(375 * kMB, 0) && !rules::WriteFitsTheClose(376 * kMB, 0),
              "the most a close writes at once is 375 MB");
        Check(rules::WriteFitsTheClose(0, 12000) && !rules::WriteFitsTheClose(0, 12001),
              "nothing is begun in the close's last 3 s");
        // Later or larger never fits where sooner or smaller did not.
        bool ordered = true;
        for (uint64_t megabytes = 0; megabytes <= 512; megabytes += 16)
            for (uint64_t elapsed = 0; elapsed <= 15000; elapsed += 500)
                if (!rules::WriteFitsTheClose(megabytes * kMB, elapsed))
                    ordered = ordered && !rules::WriteFitsTheClose((megabytes + 16) * kMB, elapsed) &&
                              !rules::WriteFitsTheClose(megabytes * kMB, elapsed + 500);
        Check(ordered, "a write that does not fit does not fit later or larger");
    }
}

int main()
{
    KeepRule();
    DriverHeader();
    MesaStream();
    CloseRule();
    std::printf("pipeline cache: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
