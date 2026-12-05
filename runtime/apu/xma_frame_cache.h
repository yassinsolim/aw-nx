#pragma once
// Decoded XMA frames kept (study row 34), with no FFmpeg in it so that the rules can be tested on a PC.
//
// The design is AlvaroEPena/bo2-360-nx's (dd18996, GPL-3.0: sdk/src/audio/xma_context.cpp:55-64,535-551): a frame is
// keyed by the hash of its bits, of the frame before it, the sample rate and the channel count; the sets are small and
// the cache is bounded; most of a match's frames are of a few sounds heard again and again (their figure: 88 to 90 %
// served, the decoder 17 to 10 % of a core, +3.8 % frames a second). Written again for this runtime; credited in
// THIRD_PARTY.md.
//
// What makes a served frame the frame the decoder would have made. XMA2 is WMA Pro in frames of 512 samples whose
// windows overlap the frame before, and the decoder (FFmpeg's wmapro code in ffmpeg-xenia) keeps state across frames:
// the overlap, the block sizes, the scale factors a block reuses. So the decoder's samples for a frame are a function
// of the frames it was given before, not of the frame alone. Two things are done about that:
//   * The KEY says which frames: the frame's packet (the bytes the decoder is given, its alignment byte included), the
//     packet before it that THIS context's decoder was given (none after the decoder is opened or flushed), the rate id
//     and the channel count. Two frames with one key have one history to the depth the key looks back: one frame.
//     That depth is the design's assumption, and `verify` checks it on real data: every frame whose key is held is
//     decoded all the same and its samples compared, and the line says "N frames, 0 differed".
//   * A served frame is not given to the decoder, so the decoder falls behind. It is brought up on the next frame that
//     is decoded: the frames served since the decoder last ran are held (their packets, in order) and given to it first,
//     their samples dropped, so the decoder is in the state it would have been in had it decoded them. The state is
//     then exact whatever the key's depth; what the assumption decides is only whether a served frame's samples are
//     the decoder's. When the decoder is flushed or opened (a context released, a voice of another rate or channel
//     count) nothing is held: the state is gone anyway. At most kMostPending frames are held; the next served frame
//     after that brings the decoder up first.
// `on` also decodes one served frame in 1,024 and compares, and switches serving off at the first difference.
//
// MW2_XMA_CACHE=off|verify|on (native_check.h's words; unset is off), MW2_XMA_CACHE_TURN=<frames> (with on: serving and
// not serving take turns every so many of the title's frames, the cache filled all the same), MW2_XMA_CACHE_MB=<MB>
// (16: 8,192 frames of 2 KB; four to a set, the least recently used of a set goes first). Whatever the mode, the keys
// of every frame are counted against three models that hold tags only (4, 16 and 64 MB) and the line says what each
// would have served: the figures that choose the bound.
#include "../native_check.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace xmacache
{
    constexpr uint32_t kSlotBytes = 2048;      // 512 samples of two channels of 16 bits: the most a frame makes
    constexpr uint32_t kWays = 4;
    constexpr uint32_t kMostPending = 64;      // frames held for the decoder to catch up with, a context's

    struct FrameId
    {
        uint64_t lo = 0, hi = 0;
        bool operator==(const FrameId& o) const { return lo == o.lo && hi == o.hi; }
    };
    using Key = FrameId;

    namespace detail
    {
        inline uint64_t Rotl(uint64_t v, int n) { return (v << n) | (v >> (64 - n)); }
        inline uint64_t Mix(uint64_t h)
        {
            h ^= h >> 33;
            h *= 0xFF51AFD7ED558CCDull;
            h ^= h >> 33;
            h *= 0xC4CEB9FE1A85EC53ull;
            h ^= h >> 33;
            return h;
        }
    }

    // 128 bits over the bytes: two streams of multiply and rotate, eight bytes a step, then mixed.
    inline FrameId Hash(const uint8_t* p, size_t n)
    {
        using detail::Rotl;
        uint64_t a = 0x9E3779B97F4A7C15ull ^ uint64_t(n), b = 0xC2B2AE3D27D4EB4Full + uint64_t(n) * 31;
        size_t i = 0;
        for (; i + 8 <= n; i += 8)
        {
            uint64_t w;
            std::memcpy(&w, p + i, 8);
            a = Rotl(a ^ (w * 0x87C37B91114253D5ull), 27) * 0x4CF5AD432745937Full + 0x52DCE729ull;
            b = Rotl(b + (w ^ 0x165667B19E3779F9ull), 31) * 0x9FB21C651E98DF25ull;
        }
        uint64_t tail = 0;
        for (size_t k = 0; i < n; i++, k += 8) tail |= uint64_t(p[i]) << k;
        a = Rotl(a ^ (tail * 0x87C37B91114253D5ull), 27) * 0x4CF5AD432745937Full;
        b = Rotl(b + (tail ^ 0x165667B19E3779F9ull), 31) * 0x9FB21C651E98DF25ull;
        FrameId id;
        id.lo = detail::Mix(a ^ Rotl(b, 32));
        id.hi = detail::Mix(b ^ Rotl(a, 17) ^ 0xD6E8FEB86659FD93ull);
        return id;
    }

    // The key of a frame: its own hash, the hash of the frame the decoder was given before it (zero for none), the
    // sample rate id and the channel count.
    inline Key MakeKey(const FrameId& frame, const FrameId& previous, uint32_t rateId, uint32_t channels)
    {
        using detail::Mix;
        using detail::Rotl;
        const uint64_t shape = (uint64_t(rateId) << 8 | channels) * 0x9E3779B97F4A7C15ull;
        Key key;
        key.lo = Mix(frame.lo ^ Rotl(previous.lo, 21) ^ shape);
        key.hi = Mix(frame.hi + Rotl(previous.hi, 43) + (shape ^ 0xA0761D6478BD642Full));
        return key;
    }

    struct CacheStats
    {
        uint64_t hits = 0, misses = 0, inserts = 0, evictions = 0, entries = 0;
    };

    // Four ways to a set, the least recently used of a set goes first. With `holdsPcm` false it is a model: tags
    // only, to count what a cache of that size would have served.
    class Cache
    {
    public:
        Cache(size_t bytes, bool holdsPcm) : holdsPcm_(holdsPcm)
        {
            size_t slots = std::max<size_t>(bytes / kSlotBytes, kWays);
            sets_ = slots / kWays;
            tags_.resize(sets_ * kWays);
            if (holdsPcm_) pcm_.resize(sets_ * kWays * size_t(kSlotBytes));
        }
        size_t Slots() const { return sets_ * kWays; }
        size_t Bytes() const { return Slots() * kSlotBytes; }

        // The samples held for `key`, copied to `out`; their size, or 0.
        uint32_t Find(const Key& key, uint8_t* out)
        {
            std::lock_guard<std::mutex> held(lock_);
            Tag* set = &tags_[(key.lo % sets_) * kWays];
            for (uint32_t w = 0; w < kWays; w++)
            {
                Tag& tag = set[w];
                if (tag.bytes && tag.key == key)
                {
                    tag.tick = ++tick_;
                    stats_.hits++;
                    if (holdsPcm_ && out) std::memcpy(out, &pcm_[(size_t(set - tags_.data()) + w) * kSlotBytes], tag.bytes);
                    return tag.bytes;
                }
            }
            stats_.misses++;
            return 0;
        }

        // Keeps `bytes` of samples (at most kSlotBytes) for `key`; the least recently used of its set goes if the set is full.
        void Insert(const Key& key, const uint8_t* pcm, uint32_t bytes)
        {
            if (!bytes || bytes > kSlotBytes) return;
            std::lock_guard<std::mutex> held(lock_);
            Tag* set = &tags_[(key.lo % sets_) * kWays];
            Tag* victim = &set[0];
            for (uint32_t w = 0; w < kWays; w++)
            {
                Tag& tag = set[w];
                if (tag.bytes && tag.key == key)
                {
                    tag.tick = ++tick_;
                    return;
                }
                if (!tag.bytes) { victim = &tag; break; }
                if (tag.tick < victim->tick) victim = &tag;
            }
            if (victim->bytes) stats_.evictions++;
            else stats_.entries++;
            victim->key = key;
            victim->bytes = bytes;
            victim->tick = ++tick_;
            stats_.inserts++;
            if (holdsPcm_ && pcm) std::memcpy(&pcm_[size_t(victim - tags_.data()) * kSlotBytes], pcm, bytes);
        }

        // Model use: whether the key was held (counted), and held from now on.
        bool Touch(const Key& key)
        {
            const bool hit = Find(key, nullptr) != 0;
            if (!hit) Insert(key, nullptr, kSlotBytes);
            return hit;
        }

        CacheStats Stats() const
        {
            std::lock_guard<std::mutex> held(lock_);
            return stats_;
        }

    private:
        struct Tag
        {
            Key key;
            uint32_t bytes = 0;
            uint32_t tick = 0;
        };
        const bool holdsPcm_;
        size_t sets_ = 0;
        std::vector<Tag> tags_;
        std::vector<uint8_t> pcm_;
        mutable std::mutex lock_;
        uint32_t tick_ = 0;
        CacheStats stats_;
    };

    // One context's frames as the decoder was given them (or was spared them): the packet before, and the packets
    // served since the decoder last ran.
    struct Stream
    {
        FrameId previous;                              // zero: the decoder was opened or flushed since
        std::vector<std::vector<uint8_t>> pending;     // served, not yet given to the decoder
        void Reset()
        {
            previous = FrameId{};
            pending.clear();
        }
    };

    struct Counters
    {
        uint64_t keyed = 0, served = 0, decoded = 0, replayed = 0, checked = 0, differed = 0, unmodelled = 0;
        uint64_t decodeNs = 0, replayNs = 0;
        uint64_t modelHits[3] = { 0, 0, 0 };
    };
    constexpr uint32_t kModelMB[3] = { 4, 16, 64 };

    inline std::string Describe(const char* heading, double seconds, const Counters& c, native_check::Mode mode, const CacheStats& held, size_t cacheBytes)
    {
        using native_check::detail::Text;
        auto share = [&](uint64_t n) { return c.keyed ? 100.0 * double(n) / double(c.keyed) : 0.0; };
        std::string line = Text("xma cache: %s%.1f s: %llu frames keyed; with a cache of %u, %u and %u MB, %.0f, %.0f and %.0f %% of them would have been held",
                                heading, seconds, (unsigned long long)c.keyed, kModelMB[0], kModelMB[1], kModelMB[2], share(c.modelHits[0]),
                                share(c.modelHits[1]), share(c.modelHits[2]));
        if (mode == native_check::Mode::kOff) return line;
        const double perFrameUs = c.decoded ? double(c.decodeNs) / 1e3 / double(c.decoded) : 0.0;
        line += Text("; %s: %llu frames served (%.0f %%), %llu decoded (%.1f us each), %llu given to the decoder to catch up (%.1f ms)",
                     mode == native_check::Mode::kVerify ? "verify" : "on", (unsigned long long)c.served, share(c.served),
                     (unsigned long long)c.decoded, perFrameUs, (unsigned long long)c.replayed, double(c.replayNs) / 1e6);
        line += Text("; held %llu frames, %.1f of %.1f MB, %llu inserts, %llu evictions; about %.1f ms of decoding saved",
                     (unsigned long long)held.entries, double(held.entries) * kSlotBytes / 1048576.0, double(cacheBytes) / 1048576.0,
                     (unsigned long long)held.inserts, (unsigned long long)held.evictions,
                     double(c.served) * perFrameUs / 1e3 - double(c.replayNs) / 1e6);
        if (c.checked || mode == native_check::Mode::kVerify)
            line += Text("; compared with a fresh decode: %llu frames, %llu differed", (unsigned long long)c.checked, (unsigned long long)c.differed);
        return line;
    }

    // The frames of every context, through one cache.
    class Engine
    {
    public:
        Engine(const native_check::Settings& settings, size_t cacheMB, uint64_t (*frames)() = nullptr, void (*arm)(bool serving) = nullptr)
            : settings_(settings), frames_(frames), arm_(arm), started_(native_check::detail::NowNanoseconds()), lastLine_(started_),
              cache_(size_t(cacheMB) << 20, settings.mode != native_check::Mode::kOff), models_{ Cache(size_t(kModelMB[0]) << 20, false),
              Cache(size_t(kModelMB[1]) << 20, false), Cache(size_t(kModelMB[2]) << 20, false) }
        {
            using native_check::detail::Text;
            next_.store(started_ + kIntervalNs);
            switch (settings.mode)
            {
                case native_check::Mode::kOff:
                    native_check::detail::Say(Text("xma cache: off: the keys of the decoded frames are counted against caches of %u, %u and %u MB "
                                                   "(MW2_XMA_CACHE=verify compares a held frame with a fresh decode, =on serves it)",
                                                   kModelMB[0], kModelMB[1], kModelMB[2]));
                    break;
                case native_check::Mode::kVerify:
                    native_check::detail::Say(Text("xma cache: MW2_XMA_CACHE=verify: every frame is decoded, and when its key is held the held "
                                                   "samples are compared with the decoder's (cache %.0f MB)", double(cache_.Bytes()) / 1048576.0));
                    break;
                default:
                    native_check::detail::Say(Text("xma cache: MW2_XMA_CACHE=on: a frame whose key is held is served without decoding, one in %u "
                                                   "decoded and compared as well, and serving is off at the first difference (cache %.0f MB%s)",
                                                   settings.sampleEvery, double(cache_.Bytes()) / 1048576.0,
                                                   settings.turnFrames ? Text("; _TURN=%u frames", settings.turnFrames).c_str() : ""));
                    break;
            }
        }

        const native_check::Settings& Settings() const { return settings_; }
        bool Disabled() const { return disabled_.load(); }

        // Gives the decoder the frames served since it last ran, in order; their samples are dropped.
        template <class Decoder>
        void CatchUp(Stream& stream, Decoder& decoder)
        {
            if (stream.pending.empty()) return;
            for (const std::vector<uint8_t>& packet : stream.pending)
            {
                const uint64_t began = native_check::detail::NowNanoseconds();
                decoder.Discard(packet.data(), uint32_t(packet.size()));
                std::lock_guard<std::mutex> held(counterLock_);
                counters_.replayed++;
                counters_.replayNs += native_check::detail::NowNanoseconds() - began;
            }
            stream.pending.clear();
        }

        // One frame of a context. `packet` is what the decoder is given; `decoder.Decode(packet, size, pcm, bytes)` decodes it and
        // writes its samples to `pcm` (kSlotBytes at most), false when it made none (warming up, or an error);
        // `decoder.Discard(packet, size)` gives it a frame and drops the samples. True when `pcm` holds the frame's samples.
        template <class Decoder>
        bool Frame(Stream& stream, Decoder& decoder, const uint8_t* packet, uint32_t size, uint32_t rateId, uint32_t channels, uint8_t* pcm, uint32_t& pcmBytes)
        {
            using native_check::Mode;
            const FrameId id = Hash(packet, size);
            const Key key = MakeKey(id, stream.previous, rateId, channels);
            bool hit[3];
            for (int m = 0; m < 3; m++) hit[m] = models_[m].Touch(key);
            {
                std::lock_guard<std::mutex> held(counterLock_);
                counters_.keyed++;
                for (int m = 0; m < 3; m++) counters_.modelHits[m] += hit[m];
            }
            bool made;
            if (settings_.mode == Mode::kOn && !disabled_.load() && ServingNow())
            {
                const uint32_t held = cache_.Find(key, pcm);
                if (held)
                {
                    bool sampled;
                    {
                        std::lock_guard<std::mutex> lock(counterLock_);
                        sampled = settings_.sampleEvery && counters_.served % settings_.sampleEvery == 0;
                        if (!sampled) counters_.served++;
                    }
                    if (!sampled)
                    {
                        if (stream.pending.size() >= kMostPending) CatchUp(stream, decoder);
                        stream.pending.emplace_back(packet, packet + size);
                        stream.previous = id;
                        pcmBytes = held;
                        Tick();
                        return true;
                    }
                    // One served frame in N is decoded as well, and the two compared.
                    std::array<uint8_t, kSlotBytes> kept;
                    std::memcpy(kept.data(), pcm, held);
                    CatchUp(stream, decoder);
                    made = Decoded(decoder, packet, size, pcm, pcmBytes);
                    stream.previous = id;
                    const bool same = made && pcmBytes == held && std::memcmp(kept.data(), pcm, held) == 0;
                    {
                        std::lock_guard<std::mutex> lock(counterLock_);
                        counters_.served++;
                        counters_.checked++;
                        counters_.differed += !same;
                    }
                    if (!same) Differed(key, held, made ? pcmBytes : 0);
                    Tick();
                    return made;
                }
            }
            // Decoded: the frames served before it first.
            CatchUp(stream, decoder);
            made = Decoded(decoder, packet, size, pcm, pcmBytes);
            stream.previous = id;
            if (made && settings_.mode != Mode::kOff)
            {
                if (settings_.mode == Mode::kVerify)
                {
                    std::array<uint8_t, kSlotBytes> held;
                    const uint32_t bytes = cache_.Find(key, held.data());
                    if (bytes)
                    {
                        const bool same = bytes == pcmBytes && std::memcmp(held.data(), pcm, bytes) == 0;
                        {
                            std::lock_guard<std::mutex> lock(counterLock_);
                            counters_.served++;
                            counters_.checked++;
                            counters_.differed += !same;
                        }
                        if (!same) Differed(key, bytes, pcmBytes);
                    }
                    else cache_.Insert(key, pcm, pcmBytes);
                }
                else cache_.Insert(key, pcm, pcmBytes);
            }
            Tick();
            return made;
        }

        Counters Read() const
        {
            std::lock_guard<std::mutex> held(counterLock_);
            return counters_;
        }
        CacheStats Held() const { return cache_.Stats(); }
        size_t CacheBytes() const { return cache_.Bytes(); }
        void Interval() { Tick(true); }

        // The end of the run: the line for the whole of it.
        void Finish()
        {
            Tick(true);
            const Counters total = Read();
            if (!total.keyed) return;
            native_check::detail::Say(Describe("the run: ", double(native_check::detail::NowNanoseconds() - started_) / 1e9, total, settings_.mode,
                                               cache_.Stats(), cache_.Bytes()));
            if (settings_.mode != native_check::Mode::kOff)
                native_check::detail::Say(native_check::detail::Text("xma cache: %llu frames served, %llu compared with a fresh decode, %llu differed%s",
                                                                     (unsigned long long)total.served, (unsigned long long)total.checked,
                                                                     (unsigned long long)total.differed,
                                                                     disabled_.load() ? "; serving was switched off at the first difference" : ""));
        }

    private:
        static constexpr uint64_t kIntervalNs = 10ull * 1000 * 1000 * 1000;

        template <class Decoder>
        bool Decoded(Decoder& decoder, const uint8_t* packet, uint32_t size, uint8_t* pcm, uint32_t& pcmBytes)
        {
            const uint64_t began = native_check::detail::NowNanoseconds();
            const bool made = decoder.Decode(packet, size, pcm, pcmBytes);
            const uint64_t took = native_check::detail::NowNanoseconds() - began;
            std::lock_guard<std::mutex> held(counterLock_);
            counters_.decoded += made;
            counters_.decodeNs += made ? took : 0;
            return made;
        }

        // With a turn: serving in the first half, decoding in the second, by the title's frames.
        bool ServingNow()
        {
            if (!settings_.turnFrames) return true;
            const bool serving = ((frames_ ? frames_() : 0) / settings_.turnFrames) % 2 == 0;
            if (armKnown_.exchange(true) && serving == serving_.load()) return serving;
            serving_.store(serving);
            if (arm_) arm_(serving);
            native_check::detail::Say(serving ? "xma cache: serving held frames" : "xma cache: decoding every frame");
            return serving;
        }

        void Differed(const Key& key, uint32_t heldBytes, uint32_t freshBytes)
        {
            const uint64_t n = ++differedLogged_;
            if (n <= 8)
                native_check::detail::Say(native_check::detail::Text("xma cache: MISMATCH a frame held under key %016llx%016llx (%u bytes) is not the decoder's (%u bytes)",
                                                                     (unsigned long long)key.hi, (unsigned long long)key.lo, heldBytes, freshBytes));
            if (settings_.mode == native_check::Mode::kOn && !disabled_.exchange(true))
            {
                if (arm_) arm_(false);
                native_check::detail::Say("xma cache: serving is off for the rest of the run");
            }
        }

        void Tick(bool force = false)
        {
            const uint64_t now = native_check::detail::NowNanoseconds();
            uint64_t due = next_.load(std::memory_order_relaxed);
            if (!force && now < due) return;
            if (!force && !next_.compare_exchange_strong(due, now + kIntervalNs)) return;
            std::string line;
            {
                std::lock_guard<std::mutex> held(lineLock_);
                const Counters total = Read();
                Counters delta = total;
                delta.keyed -= last_.keyed; delta.served -= last_.served; delta.decoded -= last_.decoded; delta.replayed -= last_.replayed;
                delta.checked -= last_.checked; delta.differed -= last_.differed; delta.decodeNs -= last_.decodeNs; delta.replayNs -= last_.replayNs;
                for (int m = 0; m < 3; m++) delta.modelHits[m] -= last_.modelHits[m];
                if (delta.keyed) line = Describe(force ? "the last " : "", double(now - lastLine_) / 1e9, delta, settings_.mode, cache_.Stats(), cache_.Bytes());
                last_ = total;
                lastLine_ = now;
            }
            if (!line.empty()) native_check::detail::Say(line);
        }

        native_check::Settings settings_;
        uint64_t (*frames_)();
        void (*arm_)(bool);
        uint64_t started_ = 0, lastLine_ = 0;
        Cache cache_;
        Cache models_[3];
        mutable std::mutex counterLock_;
        Counters counters_, last_;
        std::mutex lineLock_;
        std::atomic<uint64_t> next_{ 0 };
        std::atomic<bool> disabled_{ false };
        std::atomic<bool> armKnown_{ false }, serving_{ true };
        std::atomic<uint64_t> differedLogged_{ 0 };
    };
}
