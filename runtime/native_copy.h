#pragma once
// MW2_NATIVE_COPY: the title's own memcpy made by the host's (native_copy.cpp).
#include <cstdint>

namespace native_copy
{
    // Once the settings are read, before the title copies in earnest.
    void Start();
    // A frame is finished, on the renderer's thread: MW2_NATIVE_COPY_TURN's count.
    void Frame(bool world);
    // What MW2_NATIVE_COPY=verify held, at the end of the run.
    void Report();

    // The console's memory seen through its second window is the first
    // window's, 0x20000000 lower (guest_memory.h): the same bytes.
    constexpr uint32_t FirstWindow(uint32_t address)
    {
        return address - (uint32_t((address >> 29) == 6u) << 29);
    }
    // Whether `size` bytes at `to` and at `from` share no byte, so that what a
    // copy leaves is the same in any order.
    constexpr bool Apart(uint32_t to, uint32_t from, uint32_t size)
    {
        const uint32_t a = FirstWindow(to), b = FirstWindow(from);
        return (a >= b ? a - b : b - a) >= size;
    }
}
