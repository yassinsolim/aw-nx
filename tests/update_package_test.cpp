// A title update's package (launcher/package.cpp): one of two blocks, its file
// table and one file, is read; the same with a file whose chain of blocks leads
// back to itself is refused, not read for as long as the file says it is.
#include "launcher/package.h"

#undef NDEBUG
#include <cassert>
#include <cstring>

int main()
{
    constexpr size_t kBlock = 0x1000, kHashes = 0xB000, kTable = 0xC000, kFile = kTable + kBlock;
    std::vector<uint8_t> package(kFile + kBlock);
    std::memcpy(package.data(), "LIVE", 4);
    package[0x342] = 0xAD; package[0x343] = 0x0E;   // header size: a read-only package
    package[0x37C] = 1;                             // one block of file table, block 0
    std::memcpy(&package[kTable], "a.xexp", 6);
    package[kTable + 0x28] = 6;
    package[kTable + 0x29] = 1;                     // one block,
    package[kTable + 0x2F] = 1;                     // block 1,
    package[kTable + 0x37] = 5;                     // five bytes
    std::memcpy(&package[kFile], "bytes", 5);

    std::map<std::string, std::vector<uint8_t>> files;
    std::string error;
    assert(install::ReadPackage(package, files, error));
    assert(files.size() == 1 && files["a.xexp"] == std::vector<uint8_t>({ 'b', 'y', 't', 'e', 's' }));

    package[kTable + 0x29] = package[kTable + 0x2A] = package[kTable + 0x2B] = 0xFF;
    package[kHashes + 0x18 + 0x17] = 1;             // after block 1, block 1
    assert(!install::ReadPackage(package, files, error) && error == "a.xexp in it is cut short");
}
