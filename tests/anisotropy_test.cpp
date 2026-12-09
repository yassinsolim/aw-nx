// MW2_ANISOTROPY in Advanced Warfare (runtime/texture_filtering.h): the
// least anisotropy given to r_texFilterAnisoMin as its default, in the
// registration's own packing -- the value in the high word of r6, the range
// in the two words of r8 -- checked on a PC.
//
//   * Unset (1, the console's own) leaves the registration as the title made
//     it, whatever the range.
//   * 2, 4, 8 and 16 become the default where the range (1 to 16, the title's)
//     takes them, and the low word of r6, which is the title's, stays.
//   * Outside the range, or a range past what a sampler takes (16), the
//     title's own stays.
#include "texture_filtering.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    uint64_t Packed(uint32_t value, uint32_t low) { return (uint64_t(value) << 32) | low; }
    uint64_t Range(uint32_t least, uint32_t most) { return (uint64_t(least) << 32) | most; }
}

int main()
{
    using anisotropy::AsDefault;
    // R_RegisterDvars's r_texFilterAnisoMin: 1 by default, 1 to 16; the low
    // word is whatever lay on the title's stack.
    const uint64_t title = Packed(1, 0xDEADBEEFu), range = Range(1, 16);

    Check(AsDefault(title, range, 1) == title, "the console's own leaves the registration alone");
    for (const uint32_t asked : { 2u, 4u, 8u, 16u })
    {
        const uint64_t made = AsDefault(title, range, asked);
        Check(uint32_t(made >> 32) == asked, std::to_string(asked) + " is the default");
        Check(uint32_t(made) == 0xDEADBEEFu, std::to_string(asked) + ": the low word stays the title's");
    }
    Check(AsDefault(title, Range(1, 4), 8) == title, "8 past a range of 1 to 4: the title's own");
    Check(AsDefault(title, Range(4, 16), 2) == title, "2 under a range of 4 to 16: the title's own");
    Check(AsDefault(title, Range(1, 32), 16) == title, "a range past 16: the title's own");
    Check(AsDefault(title, Range(16, 16), 16) == Packed(16, 0xDEADBEEFu), "a range of 16 alone takes 16");
    Check(AsDefault(Packed(4, 7), range, 16) == Packed(16, 7), "a default other than 1 is replaced as well");

    std::printf("anisotropy: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
