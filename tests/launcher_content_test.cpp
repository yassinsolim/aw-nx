// The Switch launcher's scan of sdmc:/aw-nx/dlc (switch/launcher/content.cpp)
// on packages made here: a whole one is counted, and one cut short -- a copy
// from a PC stopped part-way, or a `.part` that the disc install left when the
// console lost power -- is not. The runtime refuses such a package when the
// title asks for it (ReadVolume::OpenPackage, "is incomplete"), so counting it
// let "auto" start the updated multiplayer with a Compatibility Pack it then
// does not have, and the title stops at its menu.
#include "content.h"

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{
    int failures = 0;
    int checks = 0;

    void Check(bool ok, const char* what)
    {
        checks++;
        if (!ok) { std::printf("FAIL: %s\n", what); failures++; }
    }

    void Be32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }
    void Le24(uint8_t* p, uint32_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); }

    // A read-only package of Advanced Warfare's with one file at its root,
    // `marker`, and `dataBlocks` blocks after its file table: 0xC000 bytes of
    // header, then block 0 (the file table) and the data blocks. No group
    // reaches 0xAA blocks, so there is no hash table among them.
    std::vector<uint8_t> Package(uint32_t type, const char* marker, uint32_t dataBlocks)
    {
        const uint32_t blocks = 1 + dataBlocks;
        std::vector<uint8_t> bytes(0xC000 + size_t(blocks) * 0x1000, 0);
        uint8_t* h = bytes.data();
        std::memcpy(h, "LIVE", 4);
        Be32(h + 0x340, 0xAD0E);       // header size: eleven blocks, read-only
        Be32(h + 0x344, type);
        Be32(h + 0x360, 0x41560914);
        h[0x37C] = 1;                   // the file table: one block,
        Le24(h + 0x37E, 0);             // block 0
        Be32(h + 0x395, blocks);        // blocks in all
        const char name[] = "Test Pack";
        for (size_t i = 0; name[i]; i++) h[0x412 + 2 * i] = uint8_t(name[i]);
        uint8_t* e = h + 0xC000;
        const size_t length = std::strlen(marker);
        std::memcpy(e, marker, length);
        e[0x28] = uint8_t(length);
        Le24(e + 0x29, dataBlocks);
        Le24(e + 0x2F, 1);
        e[0x32] = 0xFF; e[0x33] = 0xFF;
        Be32(e + 0x34, dataBlocks * 0x1000);
        return bytes;
    }

    void Write(const std::string& path, const std::vector<uint8_t>& bytes, size_t size)
    {
        FILE* file = std::fopen(path.c_str(), "wb");
        if (!file) { std::printf("cannot write %s\n", path.c_str()); failures++; return; }
        std::fwrite(bytes.data(), 1, size, file);
        std::fclose(file);
    }

    std::string Folder()
    {
        char base[] = "/tmp/launcher-content-XXXXXX";
        const char* made = mkdtemp(base);
        return made ? made : "";
    }

    void RemoveTree(const std::string& root)
    {
        std::string command = "rm -rf '" + root + "'";
        if (std::system(command.c_str()) != 0) std::printf("note: %s was not removed\n", root.c_str());
    }
}

int main()
{
    const std::string root = Folder();
    if (root.empty()) { std::printf("no temporary folder\n"); return 1; }
    const std::string game = root + "/game", dlc = root + "/dlc";
    mkdir(game.c_str(), 0755);
    mkdir(dlc.c_str(), 0755);
    mkdir((dlc + "/content").c_str(), 0755);

    // Compatibility Packs 1 to 5 whole, and the title update whole.
    for (int n = 1; n <= 5; n++)
    {
        const std::string marker = "dlccompat" + std::to_string(n) + ".id";
        const auto bytes = Package(2, marker.c_str(), 4);
        Write(dlc + "/content/compat" + std::to_string(n), bytes, bytes.size());
    }
    const auto update = Package(0x000B0000, "default_mp.xexp", 4);
    Write(dlc + "/content/TU_AW17", update, update.size());

    {
        const content::Found found = content::Scan(game.c_str(), dlc.c_str());
        Check(found.packages == 6, "six whole packages are counted");
        Check(found.MissingCompatibilityPacks() == 1, "pack 6 is missing");
        Check(!found.UpdateReady(), "no update without pack 6");
        Check(found.Missing() == "Compatibility Pack 6", "and pack 6 is named");
    }

    // Pack 6 cut short: its header and file table are there, its data is not
    // (a copy stopped part-way).
    const auto six = Package(2, "dlccompat6.id", 64);
    Write(dlc + "/content/compat6", six, 0xE000);
    {
        const content::Found found = content::Scan(game.c_str(), dlc.c_str());
        Check(!found.compatibility[6], "a pack cut short is not counted");
        Check(!found.UpdateReady(), "a pack cut short does not make the update ready");
        Check(found.Missing() == "Compatibility Pack 6", "a pack cut short is named as missing");
    }

    // The same, as the `.part` the disc install leaves when the power goes.
    std::remove((dlc + "/content/compat6").c_str());
    Write(dlc + "/content/compat6.part", six, 0xE000);
    {
        const content::Found found = content::Scan(game.c_str(), dlc.c_str());
        Check(!found.compatibility[6], "a .part cut short is not counted");
        Check(!found.UpdateReady(), "a .part cut short does not make the update ready");
    }

    // Whole, it is counted and the update is ready.
    std::remove((dlc + "/content/compat6.part").c_str());
    Write(dlc + "/content/compat6", six, six.size());
    {
        const content::Found found = content::Scan(game.c_str(), dlc.c_str());
        Check(found.compatibility[6], "a whole pack 6 is counted");
        Check(found.UpdateReady(), "the update is ready with all six");
        Check(found.Missing().empty(), "and nothing is named as missing");
    }

    // The title update cut short is no title update.
    Write(dlc + "/content/TU_AW17", update, 0xD000);
    {
        const content::Found found = content::Scan(game.c_str(), dlc.c_str());
        Check(found.titleUpdate.empty(), "an update cut short is not counted");
        Check(!found.UpdateReady(), "nor is the update ready");
        Check(found.Missing() == "title update 17", "and the update is what is named");
    }

    Check(content::Found{}.Missing() == "title update 17, Compatibility Packs 1, 2, 3, 4, 5, 6",
          "an empty dlc folder: everything is named");

    RemoveTree(root);
    std::printf("%d of %d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
