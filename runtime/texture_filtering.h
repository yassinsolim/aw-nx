#pragma once
// MW2_ANISOTROPY (texture_filtering.cpp): the anisotropic filtering every
// mipmapped texture gets at least, as the title's own least.
#include <cstdint>

namespace anisotropy
{
    // 1 is the console's own (each material as it asks); 16:1 the most a
    // sampler takes.
    inline constexpr uint32_t kConsole = 1, kMost = 16;

    // Advanced Warfare registers an integer dvar through one routine with its
    // value in the high word of r6 and its least and most in the high and low
    // words of r8 (title.h's T_Dvar_Register). r6 as that registration is to
    // have it: `asked` as the value where it is not the console's own and the
    // dvar's range takes it (one that goes no higher than a sampler does), else
    // as it was. The low word is the title's and stays.
    inline uint64_t AsDefault(uint64_t value, uint64_t domain, uint32_t asked)
    {
        const uint32_t least = uint32_t(domain >> 32), most = uint32_t(domain);
        if (asked == kConsole || asked < least || asked > most || most > kMost) return value;
        return (uint64_t(asked) << 32) | (value & 0xFFFFFFFFull);
    }

    // The runtime's side: a registration Advanced Warfare is about to make
    // (dvar_register.cpp), its name, type, r6 and r8 as the title passes them;
    // the r6 it is to be made with -- r_texFilterAnisoMin's with the setting
    // as its default, any other's as it was.
    uint64_t Registering(const char* name, uint32_t type, uint64_t value, uint64_t domain);
}
