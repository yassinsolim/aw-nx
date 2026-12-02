#pragma once
// The Switch's shared system fonts (libnx's pl service), which the
// achievement popup draws its texts with (toast_compose.cpp): Standard has the
// Latin, Greek and Cyrillic letters and the Japanese ones, and Chinese
// (simplified and traditional) and Korean have a font of their own each.
// Arabic has none on the console.
#include <cstddef>

namespace switch_font
{
    // PlSharedFontType, as a number: 0 standard, 1 Chinese simplified, 2 its
    // extended form, 3 Chinese traditional, 4 Korean, 5 Nintendo's symbols.
    constexpr int kStandard = 0, kChineseSimplified = 1, kChineseTraditional = 3, kKorean = 4;

    // The TrueType file in the service's memory, which stays mapped for the
    // life of the program; null where the console does not give it.
    const void* Get(int type, size_t& size);
}
