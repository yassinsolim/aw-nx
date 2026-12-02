// The console's shared fonts (shared_font.h).
#include "shared_font.h"

#include <switch.h>

const void* switch_font::Get(int type, size_t& size)
{
    // Never closed: the fonts are mapped from the service's shared memory, and
    // stay as long as the program holds the service.
    static const bool open = R_SUCCEEDED(plInitialize(PlServiceType_User));
    if (!open || type < 0 || type >= int(PlSharedFontType_Total)) return nullptr;
    PlFontData font{};
    if (R_FAILED(plGetSharedFontByType(&font, PlSharedFontType(type)))) return nullptr;
    size = font.size;
    return font.address;
}
