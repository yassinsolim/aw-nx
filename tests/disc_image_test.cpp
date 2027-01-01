// A disc image (launcher/disc.cpp) whose folder holds itself a hundred times
// over: each folder is listed once, so the reading ends and the files of the
// root are all there. Followed each time, five folders deep, it never would.
#include "launcher/disc.h"

#undef NDEBUG
#include <cassert>
#include <cstring>
#include <fstream>

int main()
{
    constexpr size_t kSector = 2048;
    std::string image(64 * kSector, '\0');
    const auto le32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; i++) image[at + i] = char(v >> (8 * i)); };
    // { left u16, right u16, sector u32, size u32, attributes u8, name length
    // u8, name }, the next entry to the right of each.
    const auto entry = [&](size_t directory, size_t at, bool last, uint32_t sector, uint32_t size,
                           uint8_t attributes, const char* name)
    {
        const size_t length = std::strlen(name), end = (at + 14 + length + 3) & ~size_t(3);
        const size_t e = directory * kSector + at;
        image[e] = image[e + 1] = image[e + 3] = 0;
        image[e + 2] = char(last ? 0 : end / 4);
        image[e + 3] = char(last ? 0 : end / 4 >> 8);
        le32(e + 4, sector); le32(e + 8, size);
        image[e + 12] = char(attributes); image[e + 13] = char(length);
        std::memcpy(&image[e + 14], name, length);
        return end;
    };
    std::memcpy(&image[32 * kSector], "MICROSOFT*XBOX*MEDIA", 20);
    le32(32 * kSector + 0x14, 33); le32(32 * kSector + 0x18, kSector);
    std::fill(image.begin() + 33 * kSector, image.begin() + 35 * kSector, char(0xFF));
    size_t at = entry(33, 0, false, 34, kSector, 0x10, "loop");
    entry(33, at, true, 40, 5, 0x80, "top.ff");
    at = entry(34, 0, false, 41, 5, 0x80, "one.ff");
    for (int i = 0; i < 100; i++) at = entry(34, at, i == 99, 34, kSector, 0x10, "a");

    const auto path = std::filesystem::temp_directory_path() / "aw-nx-disc-image-test.iso";
    { std::ofstream(path, std::ios::binary) << image; }
    std::string error;
    {
        const auto source = install::Source::Open(path, error);
        assert(source && source->Files().size() == 1 && source->Files()[0].name == "top.ff");
        assert(source->FolderFiles().size() == 1 && source->FolderFiles()[0].name == "loop/one.ff");
        assert(source->DeepFiles().empty());
    }
    std::filesystem::remove(path);
}
