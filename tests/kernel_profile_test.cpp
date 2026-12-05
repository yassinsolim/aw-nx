// Asset-free profile ABI test: synthetic settings, guest memory and save root.
#include "tests/fake_guest.h"
#include "runtime/signin.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <utility>
#include <vector>

PPC_FUNC(__imp__XamUserReadProfileSettings);
PPC_FUNC(__imp__XamUserWriteProfileSettings);

namespace kernel
{
    const std::filesystem::path& SaveRoot()
    {
        static const auto path = std::filesystem::temp_directory_path() /
            ("mw3-profile-test-" + std::to_string(SystemTime100ns()));
        return path;
    }
    void CompleteOverlapped(uint32_t address, uint32_t result)
    {
        assert(address == 0 && result == X_ERROR_SUCCESS);
    }
}
namespace
{
    uint64_t g_player[16];   // the profile id of whoever is signed in at a controller, 0 for nobody
}
namespace signin
{
    Player At(uint32_t user)
    {
        Player player;
        player.signedIn = user < 16 && g_player[user] != 0;
        player.id = user < 16 ? g_player[user] : 0;
        return player;
    }
}

namespace
{
    constexpr uint32_t kBinaryId = 0x63E83FFF;    // XPROFILE_TITLE_SPECIFIC2: Advanced Warfare's profile blob
    constexpr uint32_t kAutoAimId = 0x10040022;   // XPROFILE_GAMER_ACTION_AUTO_AIM
    constexpr uint32_t kMarkerId = 0x7E57A1D0;    // the runtime's own: the profile's Auto Aim has been decided

    // The blob as Advanced Warfare's campaign stores it: "SEMV", the version 0x15, a word, then fields of number /
    // type / value; the second is a byte, Auto Aim, at byte 17.
    std::vector<uint8_t> AwBlob(uint8_t autoAim)
    {
        return { 'S', 'E', 'M', 'V', 0, 0, 0, 0x15, 0, 0, 0, 1, 0, 2, 0, 1, 2, autoAim, 3, 2, 0x40, 0x7F, 0xA5 };
    }

    // The title's side of a profile on the fake guest: what it reads and stores for one controller.
    struct Title
    {
        struct Got
        {
            uint32_t source = 0;   // 0: not set
            uint32_t value = 0;    // of a setting that is not a blob
            std::vector<uint8_t> blob;
        };

        uint8_t* base;
        PPCContext ctx{};
        explicit Title(uint8_t* memory) : base(memory) { ctx.r1.u64 = 0x8000; }

        Got Read(uint32_t user, uint32_t id)
        {
            constexpr uint32_t ids = 0x2000, size = 0x2100, output = 0x3000;
            *GuestPtr<be32>(ids) = id;
            *GuestPtr<be32>(size) = 0;
            auto call = [&](uint32_t buffer) {
                ctx.r3.u64 = 0; ctx.r4.u64 = user; ctx.r5.u64 = 0; ctx.r6.u64 = 0;
                ctx.r7.u64 = 1; ctx.r8.u64 = ids; ctx.r9.u64 = size; ctx.r10.u64 = buffer;
                __imp__XamUserReadProfileSettings(ctx, base);
            };
            call(0);
            assert(ctx.r3.u32 == 122);
            std::memset(base + output, 0xCC, uint32_t(*GuestPtr<be32>(size)));
            call(output);
            assert(ctx.r3.u32 == X_ERROR_SUCCESS);
            const uint32_t entry = output + 8;
            Got got;
            got.source = *GuestPtr<be32>(entry);
            if (!got.source) return got;
            if ((id >> 28) == 6)
            {
                const uint32_t length = *GuestPtr<be32>(entry + 32), data = *GuestPtr<be32>(entry + 36);
                got.blob.assign(base + data, base + data + length);
            }
            else got.value = *GuestPtr<be32>(entry + 32);
            return got;
        }

        void Store(uint32_t user, uint32_t id, const std::vector<uint8_t>& blob)
        {
            constexpr uint32_t settings = 0x1000, payload = 0x4000;
            std::memset(base + settings, 0, 40);
            *GuestPtr<be32>(settings + 16) = id;
            base[settings + 24] = 6;
            *GuestPtr<be32>(settings + 32) = uint32_t(blob.size());
            *GuestPtr<be32>(settings + 36) = payload;
            std::memcpy(base + payload, blob.data(), blob.size());
            ctx.r3.u64 = 0; ctx.r4.u64 = user; ctx.r5.u64 = 1; ctx.r6.u64 = settings; ctx.r7.u64 = 0;
            __imp__XamUserWriteProfileSettings(ctx, base);
            assert(ctx.r3.u32 == X_ERROR_SUCCESS);
        }
    };

    std::filesystem::path FileOf(uint64_t player)
    {
        char name[40];
        std::snprintf(name, sizeof name, "profile_%012llx.bin", static_cast<unsigned long long>(player));
        return kernel::SaveRoot() / name;
    }

    // A profile file as an earlier build wrote it -- "MW2PROF1", a count, then id / source / length / bytes of each
    // setting -- for the runtime to find on disk.
    void Seed(const std::filesystem::path& path,
              const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& settings)
    {
        std::vector<uint8_t> file(8);
        std::memcpy(file.data(), "MW2PROF1", 8);
        auto put = [&file](uint32_t value) {
            const auto* p = reinterpret_cast<const uint8_t*>(&value);
            file.insert(file.end(), p, p + 4);
        };
        put(uint32_t(settings.size()));
        for (const auto& [id, bytes] : settings)
        {
            put(id); put(2); put(uint32_t(bytes.size()));
            file.insert(file.end(), bytes.begin(), bytes.end());
        }
        std::filesystem::create_directories(path.parent_path());
        std::FILE* f = std::fopen(path.string().c_str(), "wb");
        assert(f);
        const size_t written = std::fwrite(file.data(), 1, file.size(), f);
        assert(written == file.size());
        std::fclose(f);
    }

    // The next launch of what the last one left in `from`: a controller whose profile is a copy of that file. The
    // runtime keeps what it has read of a file in memory, so the same file would not be read from disk again.
    void Relaunch(uint64_t from, uint64_t to, uint32_t user)
    {
        std::filesystem::copy_file(FileOf(from), FileOf(to), std::filesystem::copy_options::overwrite_existing);
        g_player[user] = to;
    }
}

int main()
{
    auto* base = guest::Base();
    PPCContext ctx{};
    ctx.r1.u64 = 0x8000; // Ninth read argument (overlapped) is zero in fake memory.
    constexpr uint32_t settings = 0x1000, ids = 0x2000, size = 0x2100;
    constexpr uint32_t output = 0x3000, payload = 0x4000;
    constexpr uint32_t binaryId = 0x63E83FFF, integerId = 0x10040002;
    const uint8_t bytes[] = {0x00, 0xA5, 0xFF, 0x37};
    std::memcpy(base + payload, bytes, sizeof bytes);
    auto put = [&](uint32_t address, uint32_t value) { *GuestPtr<be32>(address) = value; };
    put(settings, 2); put(settings + 16, binaryId);
    base[settings + 24] = 6;
    put(settings + 32, sizeof bytes); put(settings + 36, payload);
    put(settings + 40, 1); put(settings + 56, integerId);
    base[settings + 64] = 1;
    put(settings + 72, 0x12345678);
    ctx.r3.u64 = 0; ctx.r4.u64 = 0; ctx.r5.u64 = 2;
    ctx.r6.u64 = settings; ctx.r7.u64 = 0;
    __imp__XamUserWriteProfileSettings(ctx, base);
    assert(ctx.r3.u32 == X_ERROR_SUCCESS);
    assert(std::filesystem::exists(kernel::SaveRoot() / "profile.bin"));

    // The third is a system setting nothing has stored and the runtime has no default for (movement control):
    // vibration, voice volume and Auto Aim have one (kernel/profile.cpp), which is not "not set".
    put(ids, binaryId); put(ids + 4, integerId); put(ids + 8, 0x10040024);
    auto read = [&](uint32_t buffer) {
        ctx.r3.u64 = 0; ctx.r4.u64 = 0; ctx.r5.u64 = 0; ctx.r6.u64 = 0;
        ctx.r7.u64 = 3; ctx.r8.u64 = ids; ctx.r9.u64 = size; ctx.r10.u64 = buffer;
        __imp__XamUserReadProfileSettings(ctx, base);
    };
    read(0);
    assert(ctx.r3.u32 == 122);
    assert(uint32_t(*GuestPtr<be32>(size)) == 8 + 3 * 40 + sizeof bytes);
    std::memset(base + output, 0xCC, uint32_t(*GuestPtr<be32>(size)));
    read(output);
    assert(ctx.r3.u32 == X_ERROR_SUCCESS);
    assert(uint32_t(*GuestPtr<be32>(output)) == 3);
    assert(uint32_t(*GuestPtr<be32>(output + 4)) == output + 8);
    const uint32_t first = output + 8, second = first + 40, missing = second + 40;
    assert(base[first + 24] == 6); // Type is a byte, not a big-endian word.
    assert(base[second + 24] == 1);
    for (uint32_t offset = 25; offset < 32; ++offset) assert(base[first + offset] == 0);
    assert(uint32_t(*GuestPtr<be32>(first)) == 2);
    assert(uint32_t(*GuestPtr<be32>(first + 32)) == sizeof bytes);
    const uint32_t data = *GuestPtr<be32>(first + 36);
    assert(data == output + 8 + 3 * 40);
    assert(std::memcmp(base + data, bytes, sizeof bytes) == 0);
    assert(uint32_t(*GuestPtr<be32>(second + 32)) == 0x12345678);
    assert(uint32_t(*GuestPtr<be32>(missing)) == 0);
    assert(base[missing + 24] == 0);

    // Advanced Warfare's Auto Aim (MigrateAutoAim in kernel/profile.cpp). The title stores its blob in 0x63E83FFF with
    // Auto Aim at byte 17; the controller of a "next launch" is a copy of the file the last one left.
    Title title(base);

    // (a) A new profile, with no file: Auto Aim is answered on. The player switches it off and the title stores the
    // blob with a 0; the next launch keeps it off, as the runtime has decided a new profile's Auto Aim too.
    g_player[1] = 0xA1;
    const Title::Got answer = title.Read(1, kAutoAimId);
    assert(answer.source == 1 && answer.value == 1);
    assert(!std::filesystem::exists(FileOf(0xA1)));
    title.Store(1, kBinaryId, AwBlob(0));
    Relaunch(0xA1, 0xA2, 2);
    assert(title.Read(2, kBinaryId).blob == AwBlob(0));
    assert(title.Read(2, kMarkerId).source != 0);

    // (b) A profile an earlier build saved with Auto Aim off, and no marker: on once, as the title first reads it, and
    // only that byte; the title then stores the 0 the player chose and the next launch keeps it. One saved with Auto
    // Aim on is left as it is.
    g_player[3] = 0xB1;
    Seed(FileOf(0xB1), { { kBinaryId, AwBlob(0) }, { 0x10040002, { 0, 0, 0, 7 } } });
    assert(title.Read(3, kBinaryId).blob == AwBlob(1));
    assert(title.Read(3, kMarkerId).source != 0);
    assert(title.Read(3, 0x10040002).value == 7);
    title.Store(3, kBinaryId, AwBlob(0));
    Relaunch(0xB1, 0xB2, 4);
    assert(title.Read(4, kBinaryId).blob == AwBlob(0));
    g_player[5] = 0xB3;
    Seed(FileOf(0xB3), { { kBinaryId, AwBlob(1) } });
    assert(title.Read(5, kBinaryId).blob == AwBlob(1));

    // (c) A blob of another shape is left byte for byte -- another version, another type or number of the first two
    // fields, not a blob of the title, or one that ends before the byte -- and the profile is decided all the same.
    std::vector<std::vector<uint8_t>> others(6, AwBlob(0));
    others[0][7] = 0x16;
    others[1][13] = 3;
    others[2][15] = 2;
    others[3][16] = 3;
    others[4][0] = 'X';
    others[5].resize(17);
    for (uint32_t i = 0; i < others.size(); ++i)
    {
        g_player[6 + i] = 0xC1 + i;
        Seed(FileOf(0xC1 + i), { { kBinaryId, others[i] } });
        assert(title.Read(6 + i, kBinaryId).blob == others[i]);
        assert(title.Read(6 + i, kMarkerId).source != 0);
    }

    // (d) The backup the runtime recovers a profile from (the save that replaced the file did not finish) goes the same
    // way: on once, written back under the real name, and the player's 0 after that is kept.
    g_player[12] = 0xD1;
    std::filesystem::path backup = FileOf(0xD1);
    backup += ".bak";
    Seed(backup, { { kBinaryId, AwBlob(0) } });
    assert(title.Read(12, kBinaryId).blob == AwBlob(1));
    assert(title.Read(12, kMarkerId).source != 0);
    assert(std::filesystem::exists(FileOf(0xD1)));
    Relaunch(0xD1, 0xD2, 13);
    assert(title.Read(13, kBinaryId).blob == AwBlob(1));
    title.Store(13, kBinaryId, AwBlob(0));
    Relaunch(0xD2, 0xD3, 14);
    assert(title.Read(14, kBinaryId).blob == AwBlob(0));

    // Delete only what this test made: its private directory.
    std::filesystem::remove_all(kernel::SaveRoot());
}
