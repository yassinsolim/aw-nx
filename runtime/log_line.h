#pragma once
// A line of a periodic report, written as it comes.
//
// The log folds a line that repeats (log.h, Repeat): lines whose numbers are
// all that tells them apart are one kind, written the 1st, 2nd, 4th, 8th time and
// counted between. That is right for a thing that goes wrong a thousand times
// and wrong for a figure said every ten seconds, which is a new line each time
// and is wanted each time -- and the table of kinds is 128 long, so which of
// them folds depends on how many other kinds the run had met by then. A report
// that is read as a series (the io:, lzx: and image pool: lines) goes through
// here, as the heartbeat's lines do: straight to the log's stream, stamped
// as the others are.
#include "log.h"

#include <cstdio>
#include <string>

namespace mw2log
{
    inline void Periodic(const std::string& text)
    {
#if defined(MW2_NO_LOGGING)
        (void)text;
#elif defined(MW2_ANDROID)
        LOGI("%s", text.c_str());
#else
        std::fprintf(stderr, "%s[i] %s\n", Stamp(), text.c_str());
#endif
    }
}
