#pragma once

#include "../guest.h"

#include <cctype>
#include <cstddef>
#include <cstdint>

namespace kernel::xex
{
    // XEX2 header layout, in guest big-endian memory. Optional-header keys
    // encode the value representation in their low byte:
    //   0: value is inline
    //   1: value is a pointer to the value word in the header
    //   other: value is an offset from the beginning of the XEX header
    //
    // Returns a guest virtual address/value exactly as the Xbox routine does.
    // Zero means the key is absent or the supplied header is malformed.
    inline uint32_t ImageHeaderField(const uint8_t* guestBase,
                                     uint32_t headerAddress,
                                     uint32_t key)
    {
        constexpr uint32_t kHeaderFixedSize = 0x18;
        constexpr uint32_t kOptionalHeaderSize = 8;
        constexpr uint32_t kXex2Magic = 0x58455832; // "XEX2"

        if (!guestBase || !headerAddress) return 0;
        if (uint64_t(headerAddress) + kHeaderFixedSize > 0x100000000ull) return 0;

        const auto* header = reinterpret_cast<const be32*>(guestBase + headerAddress);
        if (uint32_t(header[0]) != kXex2Magic) return 0;

        const uint32_t headerSize = header[2];
        const uint32_t headerCount = header[5];
        if (headerSize < kHeaderFixedSize ||
            uint64_t(headerAddress) + headerSize > 0x100000000ull)
            return 0;

        const uint32_t available = (headerSize - kHeaderFixedSize) / kOptionalHeaderSize;
        if (headerCount > available) return 0;

        const auto* optional = reinterpret_cast<const be32*>(
            guestBase + headerAddress + kHeaderFixedSize);
        for (uint32_t i = 0; i < headerCount; ++i)
        {
            const uint32_t fieldKey = optional[i * 2];
            if (fieldKey != key) continue;

            const uint32_t value = optional[i * 2 + 1];
            switch (key & 0xFF)
            {
            case 0x00:
                return value;
            case 0x01:
                // Return the guest address of the value word itself.
                return headerAddress + kHeaderFixedSize + i * kOptionalHeaderSize + 4;
            default:
                // Structured data is stored at an offset from the XEX header.
                if (value < kHeaderFixedSize ||
                    uint64_t(value) + sizeof(be32) > headerSize)
                    return 0;
                return headerAddress + value;
            }
        }
        return 0;
    }

    // One of the image's resources (XEX_HEADER_RESOURCE_INFO, key 0x2FF): its
    // address in the loaded image and its size, by its eight-letter name,
    // compared without regard to case (a title's SPA is named by its title ID
    // in hexadecimal). `header` is the XEX2 header as the file has it, `size`
    // its bytes. False where it has no resource of that name.
    inline bool FindResource(const uint8_t* header, size_t size, const char* name, uint32_t& address,
                             uint32_t& length)
    {
        constexpr uint32_t kResourceInfo = 0x2FF;
        constexpr size_t kHeaderFixedSize = 0x18, kResource = 16;
        auto be32 = [&](size_t at) {
            return uint32_t(header[at]) << 24 | uint32_t(header[at + 1]) << 16 | uint32_t(header[at + 2]) << 8 |
                   header[at + 3];
        };
        if (!header || size < kHeaderFixedSize || be32(0) != 0x58455832) return false;   // "XEX2"
        const uint32_t count = be32(20);
        for (size_t i = 0; i < count && kHeaderFixedSize + (i + 1) * 8 <= size; i++)
        {
            if (be32(kHeaderFixedSize + i * 8) != kResourceInfo) continue;
            const size_t info = be32(kHeaderFixedSize + i * 8 + 4);
            if (info + 4 > size) return false;
            const size_t end = info + be32(info);
            for (size_t at = info + 4; at + kResource <= end && at + kResource <= size; at += kResource)
            {
                bool same = true;
                for (size_t c = 0; c < 8 && same; c++)
                    same = std::toupper(uint8_t(header[at + c])) == std::toupper(uint8_t(name[c]));
                if (!same) continue;
                address = be32(at + 8);
                length = be32(at + 12);
                return true;
            }
            return false;
        }
        return false;
    }
}
