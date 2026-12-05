// The title's reads, counted, and the image packs' re-reads paced. See read_pace.h.
#include "read_pace.h"
#include "../env.h"
#include "../log_line.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <thread>

using namespace readpace;

namespace
{
    std::string Format(const char* format, ...) __attribute__((format(printf, 1, 2)));
    std::string Format(const char* format, ...)
    {
        va_list arguments;
        va_start(arguments, format);
        va_list again;
        va_copy(again, arguments);
        const int needed = std::vsnprintf(nullptr, 0, format, arguments);
        va_end(arguments);
        std::string text;
        if (needed > 0)
        {
            text.resize(size_t(needed) + 1);
            std::vsnprintf(text.data(), text.size(), format, again);
            text.resize(size_t(needed));
        }
        va_end(again);
        return text;
    }

    std::string Lower(std::string_view text)
    {
        std::string out(text);
        for (char& c : out)
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return out;
    }
    bool StartsWith(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }
    bool EndsWith(const std::string& text, const char* suffix)
    {
        const size_t n = std::char_traits<char>::length(suffix);
        return text.size() >= n && text.compare(text.size() - n, n, suffix) == 0;
    }

    double Megabytes(uint64_t bytes) { return double(bytes) / 1048576.0; }
    double Milliseconds(uint64_t nanoseconds) { return double(nanoseconds) / 1e6; }
    double Percent(uint64_t part, uint64_t whole) { return whole ? 100.0 * double(part) / double(whole) : 0.0; }

    // "guest thread 13 (routine 82440848)": every guest thread starts in the
    // same routine, so what tells them apart is the number. The title's own
    // name for it ("Database") is in the log's "thread named" line.
    std::string ShortName(const std::string& name)
    {
        const size_t at = name.find(" (");
        return at == std::string::npos ? name : name.substr(0, at);
    }

    constexpr const char* kNobody = "a thread nobody named";
}

const char* readpace::Name(Kind kind)
{
    switch (kind)
    {
        case Kind::kImage: return "image packs";
        case Kind::kPack:  return "other packs";
        case Kind::kZone:  return "fastfiles";
        case Kind::kMovie: return "movies";
        default:           return "other files";
    }
}

Kind readpace::KindOf(std::string_view fileName)
{
    if (const size_t slash = fileName.find_last_of("\\/"); slash != std::string_view::npos)
        fileName.remove_prefix(slash + 1);
    const std::string name = Lower(fileName);
    if ((StartsWith(name, "imagefile") && EndsWith(name, ".pak")) || EndsWith(name, ".ipak")) return Kind::kImage;
    if (EndsWith(name, ".pak") || EndsWith(name, ".pakm")) return Kind::kPack;
    if (EndsWith(name, ".ff")) return Kind::kZone;
    if (const size_t dot = name.rfind('.'); dot != std::string::npos && name.compare(dot, 4, ".bik") == 0)
        return Kind::kMovie;
    return Kind::kOther;
}

// ---- the ranges --------------------------------------------------------------

uint64_t Ranges::Overlap(uint64_t at, uint64_t length) const
{
    if (!length || spans_.empty()) return 0;
    const uint64_t end = at + length < at ? ~0ull : at + length;
    // The first span that ends after `at`.
    auto it = std::lower_bound(spans_.begin(), spans_.end(), at,
                               [](const Span& span, uint64_t value) { return span.end <= value; });
    uint64_t sum = 0;
    for (; it != spans_.end() && it->begin < end; ++it)
        sum += std::min(end, it->end) - std::max(at, it->begin);
    return sum;
}

bool Ranges::Add(uint64_t at, uint64_t length, size_t& spans, size_t most)
{
    if (!length) return true;
    const uint64_t begin = at, end = at + length < at ? ~0ull : at + length;
    // The spans the range touches, abutting ones included: from the first
    // that ends at or after its start to the last that starts at or before its end.
    auto first = std::lower_bound(spans_.begin(), spans_.end(), begin,
                                  [](const Span& span, uint64_t value) { return span.end < value; });
    auto last = first;
    while (last != spans_.end() && last->begin <= end) ++last;
    if (first == last)
    {
        if (spans >= most) return false;
        spans_.insert(first, Span{ begin, end });
        spans++;
        return true;
    }
    first->begin = std::min(begin, first->begin);
    first->end = std::max(end, (last - 1)->end);
    const size_t gone = size_t(last - first) - 1;
    spans_.erase(first + 1, last);
    spans -= gone;
    return true;
}

void Ranges::Clear(size_t& spans)
{
    spans -= std::min(spans, spans_.size());
    spans_.clear();
}

// ---- the tallies -------------------------------------------------------------

void Counts::Add(const Counts& other)
{
    reads += other.reads;
    bytes += other.bytes;
    again += other.again;
    readsAgain += other.readsAgain;
    sequential += other.sequential;
    nanoseconds += other.nanoseconds;
    slowest = std::max(slowest, other.slowest);
}

void Pacing::Add(const Pacing& other)
{
    waits += other.waits;
    nanoseconds += other.nanoseconds;
    longest = std::max(longest, other.longest);
    bytes += other.bytes;
}

Counts Window::All() const
{
    Counts sum;
    for (const Counts& counts : kind) sum.Add(counts);
    return sum;
}

void Window::Add(const Window& other)
{
    for (size_t k = 0; k < kKinds; k++) kind[k].Add(other.kind[k]);
    for (const Thread& theirs : other.threads)
    {
        auto mine = std::find_if(threads.begin(), threads.end(), [&](const Thread& t) { return t.name == theirs.name; });
        if (mine == threads.end())
        {
            threads.push_back(theirs);
            continue;
        }
        for (size_t k = 0; k < kKinds; k++) mine->kind[k].Add(theirs.kind[k]);
    }
    pacing.Add(other.pacing);
}

// ---- the book ----------------------------------------------------------------

uint32_t Book::Register(std::string_view name, std::string_view key)
{
    std::string text(key);
    if (auto it = ids_.find(text); it != ids_.end()) return it->second;
    const uint32_t id = uint32_t(files_.size());
    File& file = files_.emplace_back();
    file.name = std::string(name);
    file.kind = readpace::KindOf(name);
    ids_.emplace(std::move(text), id);
    return id;
}

Kind Book::KindOf(uint32_t file) const { return file < files_.size() ? files_[file].kind : Kind::kOther; }

uint64_t Book::SeenInLevel(uint32_t file, uint64_t at, uint64_t length) const
{
    return file < files_.size() ? files_[file].level.Overlap(at, length) : 0;
}

Window::Thread& Book::ThreadFor(const char* name)
{
    const char* key = name ? name : kNobody;
    if (auto it = threadAt_.find(key); it != threadAt_.end()) return window_.threads[it->second];
    threadAt_.emplace(key, window_.threads.size());
    Window::Thread& thread = window_.threads.emplace_back();
    thread.name = key;
    return thread;
}

uint64_t Book::Note(uint32_t file, uint64_t at, uint64_t got, uint64_t nanoseconds, const char* thread)
{
    if (file >= files_.size()) return 0;
    File& f = files_[file];
    const uint64_t before = std::min(f.run.Overlap(at, got), got);
    if (got)
    {
        if (!f.run.Add(at, got, runSpans_, most_)) full_ = true;
        f.level.Add(at, got, levelSpans_, most_);
    }
    Counts one;
    one.reads = 1;
    one.bytes = got;
    one.again = before;
    one.readsAgain = got && before == got ? 1 : 0;
    one.sequential = f.lastEnd == at ? 1 : 0;
    one.nanoseconds = nanoseconds;
    one.slowest = nanoseconds;
    f.lastEnd = at + got;
    f.counts.Add(one);
    window_.kind[size_t(f.kind)].Add(one);
    ThreadFor(thread).kind[size_t(f.kind)].Add(one);
    return before;
}

void Book::NotePaced(uint64_t bytes, uint64_t waitedNanoseconds)
{
    Pacing one;
    one.waits = 1;
    one.nanoseconds = waitedNanoseconds;
    one.longest = waitedNanoseconds;
    one.bytes = bytes;
    window_.pacing.Add(one);
}

void Book::LevelBegan()
{
    for (File& file : files_)
    {
        file.level.Clear(levelSpans_);
        // The first read of a file in a level is not the continuation of the
        // last one of the level before.
        file.lastEnd = ~0ull;
    }
}

Window Book::Take()
{
    Window taken = std::move(window_);
    window_ = Window{};
    threadAt_.clear();
    total_.Add(taken);
    return taken;
}

Window Book::Total() const
{
    Window sum = total_;
    sum.Add(window_);
    return sum;
}

std::vector<FileTotals> Book::Top(size_t count) const
{
    std::vector<FileTotals> top;
    for (const File& file : files_)
        if (file.counts.reads) top.push_back({ file.name, file.kind, file.counts });
    std::sort(top.begin(), top.end(), [](const FileTotals& a, const FileTotals& b) {
        return a.counts.bytes != b.counts.bytes ? a.counts.bytes > b.counts.bytes : a.name < b.name;
    });
    if (top.size() > count) top.resize(count);
    return top;
}

// ---- the disc ----------------------------------------------------------------

uint64_t Pace::Reserve(uint64_t now, uint64_t bytes, double rate, uint64_t longest)
{
    if (rate <= 0) return now;
    uint64_t at = std::max(next_, now);
    if (at - now > longest) at = now + longest;
    next_ = at + uint64_t(double(bytes) * 1e9 / rate);
    return at;
}

// ---- the rules ---------------------------------------------------------------

bool readpace::TurnPaced(uint32_t turnFrames, uint64_t frames)
{
    return turnFrames == 0 || (frames / turnFrames) % 2 == 0;
}

bool readpace::Eligible(const Settings& settings, double secondsSinceLevel, uint64_t frames)
{
    return settings.Rate() > 0 && secondsSinceLevel >= 0 && secondsSinceLevel >= settings.afterSeconds &&
           TurnPaced(settings.turnFrames, frames);
}

bool readpace::Waits(const Settings& settings, Kind kind, double secondsSinceLevel, uint64_t frames,
                     uint64_t length, uint64_t seenInLevel)
{
    return kind == Kind::kImage && length > 0 && seenInLevel * 2 >= length &&
           Eligible(settings, secondsSinceLevel, frames);
}

// ---- the lines ---------------------------------------------------------------

std::vector<std::string> readpace::Describe(const Window& window, double seconds, const char* heading, bool pacingOn)
{
    std::vector<std::string> lines;
    const Counts all = window.All();
    if (!all.reads && !window.pacing.waits) return lines;

    std::string line = Format("io: %s%.1f s: %llu reads, %.1f MB, %.1f MB of it read before (%.0f %%)", heading, seconds,
                              (unsigned long long)all.reads, Megabytes(all.bytes), Megabytes(all.again),
                              Percent(all.again, all.bytes));
    for (size_t k = 0; k < kKinds; k++)
    {
        const Counts& c = window.kind[k];
        if (!c.reads) continue;
        line += Format(" | %s: %llu reads, %.1f MB, %.1f MB before (%.0f %%), %.0f ms in the reads",
                       Name(Kind(k)), (unsigned long long)c.reads, Megabytes(c.bytes), Megabytes(c.again),
                       Percent(c.again, c.bytes), Milliseconds(c.nanoseconds));
        if (c.nanoseconds) line += Format(" (%.1f MB a second while reading)", Megabytes(c.bytes) / (double(c.nanoseconds) / 1e9));
        line += Format(", %llu in sequence, the slowest %.1f ms", (unsigned long long)c.sequential, Milliseconds(c.slowest));
    }
    lines.push_back(std::move(line));

    // By thread, the busiest first.
    std::vector<const Window::Thread*> threads;
    for (const Window::Thread& thread : window.threads) threads.push_back(&thread);
    auto bytesOf = [](const Window::Thread* t) {
        uint64_t sum = 0;
        for (const Counts& c : t->kind) sum += c.bytes;
        return sum;
    };
    std::sort(threads.begin(), threads.end(), [&](const Window::Thread* a, const Window::Thread* b) { return bytesOf(a) > bytesOf(b); });
    std::string by;
    for (const Window::Thread* thread : threads)
    {
        Counts sum;
        for (const Counts& c : thread->kind) sum.Add(c);
        if (!sum.reads) continue;
        const Counts& image = thread->kind[size_t(Kind::kImage)];
        by += Format("%s%s: %llu reads, %.1f MB, %.0f ms in the reads (%.0f %% of the time), image packs %.1f MB (%.0f %% before)",
                     by.empty() ? "" : " | ", ShortName(thread->name).c_str(), (unsigned long long)sum.reads,
                     Megabytes(sum.bytes), Milliseconds(sum.nanoseconds),
                     seconds > 0 ? 100.0 * (double(sum.nanoseconds) / 1e9) / seconds : 0.0, Megabytes(image.bytes),
                     Percent(image.again, image.bytes));
    }
    if (!by.empty()) lines.push_back("io: by thread: " + by);

    if (window.pacing.waits)
        lines.push_back(Format("io: read pace: %llu image re-reads of %.1f MB held to the rate, delayed %.0f ms in all (%.1f ms each, the longest %.1f ms)",
                               (unsigned long long)window.pacing.waits, Megabytes(window.pacing.bytes),
                               Milliseconds(window.pacing.nanoseconds),
                               Milliseconds(window.pacing.nanoseconds) / double(window.pacing.waits),
                               Milliseconds(window.pacing.longest)));
    else if (pacingOn)
        lines.push_back("io: read pace: no re-read was held to the rate");
    return lines;
}

std::vector<std::string> readpace::DescribeFiles(const std::vector<FileTotals>& files)
{
    std::vector<std::string> lines;
    std::string line;
    for (const FileTotals& file : files)
        line += Format("%s%s: %llu reads, %.1f MB (%.0f %% before)", line.empty() ? "" : " | ", file.name.c_str(),
                       (unsigned long long)file.counts.reads, Megabytes(file.counts.bytes),
                       Percent(file.counts.again, file.counts.bytes));
    if (!line.empty()) lines.push_back("io: the files read most: " + line);
    return lines;
}

// ---- the title's side --------------------------------------------------------

namespace
{
    constexpr uint64_t kIntervalNanoseconds = 10ull * 1000 * 1000 * 1000;
    // No read waits longer than this for its turn, whatever the disc has been
    // asked for before it: a read of many megabytes at a slow rate would
    // otherwise hold every later one for seconds.
    constexpr uint64_t kLongestWait = 1000ull * 1000 * 1000;

    uint64_t NowNanoseconds()
    {
        return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    Settings FromEnvironment()
    {
        Settings settings;
        settings.megabytes = std::max(0.0, env::Real("MW2_READ_PACE", 0.0));
        settings.turnFrames = uint32_t(std::min<uint64_t>(env::Number("MW2_READ_PACE_TURN", 0), 1u << 30));
        settings.afterSeconds = std::max(0.0, env::Real("MW2_READ_PACE_AFTER", 45.0));
        if (settings.megabytes > 0)
            mw2log::Periodic(Format("io: MW2_READ_PACE=%g: a re-read of an image pack (a range already read since the level"
                                    " was asked for) waits its turn at %g MB a second, from %.0f s after the level's loading"
                                    " screen is asked for; a read of anything new, a load and every other file go at the"
                                    " card's speed%s",
                                    settings.megabytes, settings.megabytes, settings.afterSeconds,
                                    settings.turnFrames
                                        ? Format("; MW2_READ_PACE_TURN=%u: paced and not paced take turns every %u of the title's frames",
                                                 settings.turnFrames, settings.turnFrames).c_str()
                                        : ""));
        else if (settings.turnFrames)
            mw2log::Periodic("io: MW2_READ_PACE_TURN does nothing without MW2_READ_PACE");
        return settings;
    }

    Settings& Config()
    {
        static Settings settings = FromEnvironment();
        return settings;
    }

    std::mutex g_lock;
    Book g_book;
    Pace g_pace;
    uint64_t (*g_frames)() = nullptr;
    void (*g_arm)(bool) = nullptr;
    bool g_armKnown = false, g_armOn = false;
    bool g_haveLevel = false;
    uint64_t g_levelAt = 0, g_started = 0, g_lastLine = 0;

    // The turn's arm, as the log and each second's report line say it. Under the lock.
    void NoteArm(bool paced)
    {
        if (g_armKnown && paced == g_armOn) return;
        g_armKnown = true;
        g_armOn = paced;
        if (g_arm) g_arm(paced);
        mw2log::Periodic(paced ? "io: read pace on" : "io: read pace off");
    }
}

File readpace::Register(std::string_view name, std::string_view key)
{
    Config();   // the settings are said when the first file is opened
    std::lock_guard held(g_lock);
    File file;
    file.id = g_book.Register(name, key);
    file.kind = g_book.KindOf(file.id);
    file.counted = true;
    return file;
}

void readpace::LevelLoading()
{
    const uint64_t now = NowNanoseconds();
    std::lock_guard held(g_lock);
    g_book.LevelBegan();
    g_levelAt = now;
    g_haveLevel = true;
}

void readpace::Before(const File& file, uint64_t at, uint64_t length)
{
    const Settings& settings = Config();
    if (!file.counted || settings.Rate() <= 0) return;
    const uint64_t now = NowNanoseconds();
    const uint64_t frames = g_frames ? g_frames() : 0;
    uint64_t until = 0;
    {
        std::lock_guard held(g_lock);
        const double since = g_haveLevel ? double(now - g_levelAt) / 1e9 : -1.0;
        NoteArm(Eligible(settings, since, frames));
        if (!Waits(settings, file.kind, since, frames, length, g_book.SeenInLevel(file.id, at, length))) return;
        until = g_pace.Reserve(now, length, settings.Rate(), kLongestWait);
        g_book.NotePaced(length, until > now ? until - now : 0);
    }
    if (until > now) std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::nanoseconds(until)));
}

void readpace::After(const File& file, uint64_t at, uint64_t got, uint64_t nanoseconds, const char* thread)
{
    if (!file.counted) return;
    const uint64_t now = NowNanoseconds();
    std::vector<std::string> lines;
    {
        std::lock_guard held(g_lock);
        if (!g_started) g_started = g_lastLine = now;
        g_book.Note(file.id, at, got, nanoseconds, thread);
        if (now - g_lastLine >= kIntervalNanoseconds)
        {
            lines = Describe(g_book.Take(), double(now - g_lastLine) / 1e9, "", Config().Rate() > 0);
            g_lastLine = now;
        }
    }
    for (const std::string& line : lines) mw2log::Periodic(line);
}

void readpace::Report()
{
    std::vector<std::string> lines;
    {
        std::lock_guard held(g_lock);
        if (!g_started) return;
        const uint64_t now = NowNanoseconds();
        const bool pacing = Config().Rate() > 0;
        lines = Describe(g_book.Take(), double(now - g_lastLine) / 1e9, "the last ", pacing);
        g_lastLine = now;
        for (std::string& line : Describe(g_book.Total(), double(now - g_started) / 1e9, "the run: ", pacing))
            lines.push_back(std::move(line));
        if (g_book.Full())
            lines.push_back("io: the table of ranges was full: what is said to be read before is at least that");
        for (std::string& line : DescribeFiles(g_book.Top(8))) lines.push_back(std::move(line));
    }
    for (const std::string& line : lines) mw2log::Periodic(line);
}

void readpace::UseFrameClock(uint64_t (*frames)()) { g_frames = frames; }
void readpace::UseArmNote(void (*arm)(bool paced)) { g_arm = arm; }

void readpace::Configure(const Settings& settings)
{
    Config() = settings;
    std::lock_guard held(g_lock);
    g_book = Book();
    g_pace = Pace();
    g_haveLevel = false;
    g_armKnown = false;
    g_levelAt = g_started = g_lastLine = 0;
}

Window readpace::Totals()
{
    std::lock_guard held(g_lock);
    return g_book.Total();
}
