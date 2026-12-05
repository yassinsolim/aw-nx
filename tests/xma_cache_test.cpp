// The decoded XMA frame cache (runtime/apu/xma_frame_cache.h): the rules alone, on a PC, with decoders made up here.
//
//   * The hash of a frame's bytes: the same bytes the same hash, no two of 200,000 random packets the same, one bit
//     of a packet changing all of it; the key takes the frame before, the rate id and the channels.
//   * The cache: four ways to a set, the least recently used of a full set goes first, the samples come back as they
//     went in, nothing is held past its bound, a model holds tags only and counts the same hits.
//   * What makes a served frame the decoder's: a decoder whose samples depend on the frame and the one before it (the
//     key's depth) and whose state is the packets it has been given -- fed a stream of loops, resets and other
//     voices -- gives the same samples through the cache, serving, as straight, and its state is the same once the
//     frames it was spared have been given to it. A decoder that looks back two frames is caught by `verify`
//     (differences counted, a MISMATCH line) and, serving one frame in N compared, switched off at the first.
//   * The turn alternates serving and decoding; a run of served frames longer than the most held is caught up with.
//   * The lines the log gets say the figures that were counted.
#include "apu/xma_frame_cache.h"

#include <cstdio>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAILED: %s\n", what.c_str());
    }

    std::mutex g_linesLock;
    std::vector<std::string> g_lines;
    void Hear(const std::string& line)
    {
        std::lock_guard<std::mutex> held(g_linesLock);
        g_lines.push_back(line);
    }
    bool Heard(const std::string& part)
    {
        std::lock_guard<std::mutex> held(g_linesLock);
        for (const std::string& line : g_lines)
            if (line.find(part) != std::string::npos) return true;
        return false;
    }
    void Forget()
    {
        std::lock_guard<std::mutex> held(g_linesLock);
        g_lines.clear();
    }

    using namespace xmacache;
    using native_check::Mode;

    void Hashing()
    {
        std::mt19937_64 rng(1);
        std::set<std::pair<uint64_t, uint64_t>> seen;
        bool deterministic = true, collided = false, flipped = true;
        for (int i = 0; i < 200000; i++)
        {
            // At least eight bytes, the first four a counter: no two of the packets are the same bytes.
            std::vector<uint8_t> packet(8 + rng() % 600);
            for (uint8_t& b : packet) b = uint8_t(rng());
            std::memcpy(packet.data(), &i, sizeof i);
            const FrameId id = Hash(packet.data(), packet.size());
            deterministic &= id == Hash(packet.data(), packet.size());
            collided |= !seen.insert({ id.lo, id.hi }).second;
            if (i < 10000)
            {
                const size_t bit = size_t(rng() % (packet.size() * 8));
                packet[bit / 8] ^= uint8_t(1 << (bit % 8));
                const FrameId other = Hash(packet.data(), packet.size());
                // Every bit of the packet counts, and about half of each half of the hash differs.
                flipped &= other.lo != id.lo && other.hi != id.hi &&
                           __builtin_popcountll(other.lo ^ id.lo) > 12 && __builtin_popcountll(other.hi ^ id.hi) > 12;
            }
        }
        Check(deterministic, "the same bytes, the same hash");
        Check(!collided, "no two of 200,000 random packets have one 128-bit hash");
        Check(flipped, "one bit of a packet changes both halves of its hash, in many bits");
        const uint8_t two[2] = { 'a', 'b' }, three[3] = { 'a', 'b', 0 };
        Check(!(Hash(two, 2) == Hash(three, 3)), "a zero byte more is another packet");

        const FrameId a = Hash(two, 2), b = Hash(three, 3);
        const Key k = MakeKey(a, b, 1, 2);
        Check(!(k == MakeKey(a, b, 2, 2)) && !(k == MakeKey(a, b, 1, 1)), "the rate id and the channels are in the key");
        Check(!(k == MakeKey(a, a, 1, 2)) && !(k == MakeKey(b, a, 1, 2)) && !(k == MakeKey(a, FrameId{}, 1, 2)), "so are the frame and the one before it, in order");
        Check(k == MakeKey(a, b, 1, 2), "and the key is the same for the same");
    }

    Key SetKey(uint64_t set, uint64_t n, uint64_t sets) { return Key{ set + n * sets, n * 7919 + 1 }; }

    void Caching()
    {
        Cache cache(size_t(kSlotBytes) * 8 * kWays, true);   // 8 sets
        const uint64_t sets = cache.Slots() / kWays;
        Check(sets == 8 && cache.Bytes() == size_t(kSlotBytes) * 8 * kWays, "eight sets of four ways, 2 KB a slot");
        std::vector<uint8_t> pcm(kSlotBytes), out(kSlotBytes);
        auto fill = [&](uint8_t seed) { for (uint32_t i = 0; i < kSlotBytes; i++) pcm[i] = uint8_t(seed + i * 3); };
        for (uint64_t n = 0; n < kWays; n++)
        {
            fill(uint8_t(n));
            cache.Insert(SetKey(3, n, sets), pcm.data(), 1000 + uint32_t(n));
        }
        Check(cache.Stats().entries == kWays && cache.Stats().evictions == 0, "four keys of one set all held");
        Check(cache.Find(SetKey(3, 0, sets), out.data()) == 1000, "the first is held, at its size");
        fill(0);
        Check(std::memcmp(out.data(), pcm.data(), 1000) == 0, "and its samples are what went in");
        // 0 was just used; 1 is the least recently used now.
        fill(9);
        cache.Insert(SetKey(3, 4, sets), pcm.data(), 1004);
        Check(cache.Stats().evictions == 1, "a fifth key of the set evicts one");
        Check(cache.Find(SetKey(3, 1, sets), nullptr) == 0, "the least recently used");
        Check(cache.Find(SetKey(3, 0, sets), nullptr) != 0 && cache.Find(SetKey(3, 2, sets), nullptr) != 0 && cache.Find(SetKey(3, 4, sets), nullptr) != 0, "and no other");
        cache.Insert(SetKey(5, 1, sets), pcm.data(), kSlotBytes + 1);
        Check(cache.Find(SetKey(5, 1, sets), nullptr) == 0, "more than a slot holds is not held");
        for (uint64_t n = 0; n < 1000; n++) cache.Insert(SetKey(n % sets, n, sets), pcm.data(), 100);
        Check(cache.Stats().entries <= cache.Slots(), "never more held than there are slots");

        Cache model(size_t(kSlotBytes) * 8 * kWays, false), real(size_t(kSlotBytes) * 8 * kWays, true);
        std::mt19937 rng(5);
        uint64_t modelHits = 0, realHits = 0;
        for (int i = 0; i < 20000; i++)
        {
            const Key key{ rng() % 40, 1 };
            modelHits += model.Touch(key);
            if (real.Find(key, nullptr)) realHits++;
            else real.Insert(key, pcm.data(), 64);
        }
        Check(modelHits == realHits && modelHits > 0, "a model holds tags only and counts the hits a cache of that size has");
    }

    // A decoder that is the packets it was given: its samples are made from the last `depth` of them. depth 1: the
    // frame and the one before (the key's reach); 2: one more.
    template <int Depth>
    struct Fake
    {
        std::vector<uint8_t> given[2];     // the last two packets, [0] the latest
        uint32_t warm = 0;
        void Take(const uint8_t* p, uint32_t n)
        {
            given[1] = given[0];
            given[0].assign(p, p + n);
            warm++;
        }
        bool Decode(const uint8_t* p, uint32_t n, uint8_t* pcm, uint32_t& bytes)
        {
            std::vector<uint8_t> before = given[0], before2 = given[1];
            Take(p, n);
            if (before.empty()) return false;   // the first frame after a flush makes nothing
            bytes = 1024;
            uint64_t h = 1469598103934665603ull;
            for (uint8_t b : given[0]) h = (h ^ b) * 1099511628211ull;
            for (uint8_t b : before) h = (h ^ b) * 1099511628211ull + 7;
            if (Depth > 1) for (uint8_t b : before2) h = (h ^ b) * 1099511628211ull + 13;
            for (uint32_t i = 0; i < bytes; i++) pcm[i] = uint8_t((h >> ((i % 8) * 8)) ^ i);
            return true;
        }
        void Discard(const uint8_t* p, uint32_t n) { Take(p, n); }
        void Reset() { given[0].clear(); given[1].clear(); warm = 0; }
    };

    std::vector<uint8_t> Packet(uint32_t voice, uint32_t index)
    {
        std::vector<uint8_t> p(40 + voice % 7);
        for (size_t i = 0; i < p.size(); i++) p[i] = uint8_t(voice * 31 + index * 17 + i * 5);
        return p;
    }

    uint64_t g_frames = 0;
    std::vector<bool> g_arms;
    uint64_t Frames() { return g_frames; }
    void Arm(bool serving) { g_arms.push_back(serving); }

    native_check::Settings Set(Mode mode, uint32_t turn = 0, uint32_t every = 1024) { return { mode, turn, every }; }

    // A script: voices of loops of a few frames played again and again, one after another, with the decoder flushed
    // between some of them. Through the engine and straight; whether the samples are the same.
    template <int Depth>
    struct Run
    {
        int frames = 0, made = 0, same = 0, different = 0;
        bool stateSame = true;
    };

    template <int Depth>
    Run<Depth> Play(Engine& engine, uint32_t seed, int length)
    {
        std::mt19937 rng(seed);
        Fake<Depth> through, straight;
        Stream stream;
        Run<Depth> run;
        uint32_t voice = 0, index = 0, loop = 6 + rng() % 20;
        std::vector<uint8_t> a(kSlotBytes), b(kSlotBytes);
        for (int i = 0; i < length; i++)
        {
            if (rng() % 150 == 0)
            {
                voice = rng() % 5;
                index = 0;
                loop = 6 + rng() % 20;
                if (rng() % 2)
                {
                    // The context is released: the decoder flushed.
                    stream.Reset();
                    through.Reset();
                    straight.Reset();
                }
            }
            const std::vector<uint8_t> packet = Packet(voice, index);
            index = (index + 1) % loop;
            uint32_t bytesA = 0, bytesB = 0;
            const bool madeThrough = engine.Frame(stream, through, packet.data(), uint32_t(packet.size()), 1, 1, a.data(), bytesA);
            const bool madeStraight = straight.Decode(packet.data(), uint32_t(packet.size()), b.data(), bytesB);
            run.frames++;
            if (madeThrough != madeStraight)
            {
                run.different++;
                continue;
            }
            if (!madeThrough) continue;
            run.made++;
            if (bytesA == bytesB && std::memcmp(a.data(), b.data(), bytesA) == 0) run.same++;
            else run.different++;
        }
        engine.CatchUp(stream, through);
        run.stateSame = through.given[0] == straight.given[0] && through.given[1] == straight.given[1];
        return run;
    }

    void Serving()
    {
        Forget();
        // A decoder that looks back as far as the key does: serving is exact, and the decoder is exact after it.
        {
            Engine engine(Set(Mode::kOn, 0, 0), 1);
            const Run<1> run = Play<1>(engine, 11, 60000);
            const Counters c = engine.Read();
            Check(run.different == 0 && run.same == run.made && run.made > 50000, "serving: the samples are the decoder's, " + std::to_string(run.made) + " frames of them");
            Check(c.served > 40000 && c.replayed > 0 && c.served + c.decoded >= uint64_t(run.made), "most of them served (" + std::to_string(c.served) + "), the decoder given the spared frames to catch up (" + std::to_string(c.replayed) + ")");
            Check(run.stateSame, "and the decoder's state is the same as if it had decoded every one");
            Check(Heard("xma cache: MW2_XMA_CACHE=on: a frame whose key is held is served without decoding"), "the start line says what runs");
        }
        // Verify: every frame decoded, the held ones compared.
        {
            Forget();
            Engine engine(Set(Mode::kVerify), 1);
            const Run<1> run = Play<1>(engine, 12, 40000);
            const Counters c = engine.Read();
            Check(run.different == 0 && run.same == run.made && c.checked > 20000 && c.differed == 0, "verify of a decoder of the key's reach: " + std::to_string(c.checked) + " frames compared, 0 differed");
            Check(c.served == c.checked, "verify counts the frames it could have served");
            engine.Finish();
            Check(Heard("xma cache: " + std::to_string(c.served) + " frames served, " + std::to_string(c.checked) + " compared with a fresh decode, 0 differed"), "the last line says N frames, 0 differed");
        }
        // A decoder that looks back further than the key: verify says so.
        {
            Forget();
            Engine engine(Set(Mode::kVerify), 1);
            Play<2>(engine, 13, 40000);
            const Counters c = engine.Read();
            Check(c.differed > 0 && Heard("xma cache: MISMATCH a frame held under key"), "verify of a decoder that looks back two: " + std::to_string(c.differed) + " differed, and the line says so");
        }
        // Serving one frame in N compared: off at the first difference.
        {
            Forget();
            Engine engine(Set(Mode::kOn, 0, 4), 1);
            Play<2>(engine, 14, 40000);
            const Counters c = engine.Read();
            Check(engine.Disabled() && c.differed >= 1 && Heard("xma cache: serving is off for the rest of the run"), "a sampled difference switches serving off");
            const uint64_t servedThen = c.served;
            Play<2>(engine, 15, 5000);
            Check(engine.Read().served == servedThen, "and no frame is served after it");
        }
    }

    void Turn()
    {
        Forget();
        g_arms.clear();
        Engine engine(Set(Mode::kOn, 100, 0), 1, &Frames, &Arm);
        Fake<1> decoder;
        Stream stream;
        std::vector<uint8_t> pcm(kSlotBytes);
        uint64_t servedFirst = 0;
        for (g_frames = 0; g_frames < 400; g_frames++)
        {
            const std::vector<uint8_t> packet = Packet(0, uint32_t(g_frames % 9));
            uint32_t bytes = 0;
            engine.Frame(stream, decoder, packet.data(), uint32_t(packet.size()), 1, 1, pcm.data(), bytes);
            if (g_frames == 99) servedFirst = engine.Read().served;
        }
        const Counters c = engine.Read();
        Check(servedFirst > 50, "in the first turn the held frames are served");
        Check(c.served > servedFirst && c.served < 300, "the second turn decodes: " + std::to_string(c.served) + " served of 400");
        Check(g_arms == std::vector<bool>({ true, false, true, false }), "each change of arm is told");
        Check(Heard("xma cache: serving held frames") && Heard("xma cache: decoding every frame"), "and logged");
        g_frames = 0;
    }

    void LongRuns()
    {
        // 200 frames in a row all served: the decoder is given the spared ones at the most held, and is exact after.
        Forget();
        Engine engine(Set(Mode::kOn, 0, 0), 1);
        Fake<1> through, straight;
        Stream stream;
        std::vector<uint8_t> a(kSlotBytes), b(kSlotBytes);
        bool same = true;
        for (int i = 0; i < 2000; i++)
        {
            const std::vector<uint8_t> packet = Packet(1, uint32_t(i % 5));
            uint32_t bytesA = 0, bytesB = 0;
            const bool madeA = engine.Frame(stream, through, packet.data(), uint32_t(packet.size()), 2, 2, a.data(), bytesA);
            const bool madeB = straight.Decode(packet.data(), uint32_t(packet.size()), b.data(), bytesB);
            same &= madeA == madeB && (!madeA || (bytesA == bytesB && std::memcmp(a.data(), b.data(), bytesA) == 0));
            Check(stream.pending.size() <= kMostPending, "never more held than the most");
        }
        Check(same, "a loop of five frames served for 2,000 frames: the samples are the decoder's");
        const Counters c = engine.Read();
        Check(c.replayed >= kMostPending && c.served > 1900, "the decoder was caught up with at the most held (" + std::to_string(c.replayed) + " frames) and the rest served");
        engine.CatchUp(stream, through);
        Check(through.given[0] == straight.given[0] && through.given[1] == straight.given[1], "and is in the state of the one that decoded them all");
    }

    void Lines()
    {
        Forget();
        Engine engine(Set(Mode::kOff), 1);
        Fake<1> decoder;
        Stream stream;
        std::vector<uint8_t> pcm(kSlotBytes);
        for (int i = 0; i < 1000; i++)
        {
            const std::vector<uint8_t> packet = Packet(2, uint32_t(i % 20));
            uint32_t bytes = 0;
            engine.Frame(stream, decoder, packet.data(), uint32_t(packet.size()), 0, 1, pcm.data(), bytes);
        }
        const Counters c = engine.Read();
        Check(c.keyed == 1000 && c.served == 0 && c.modelHits[2] > 900, "off: the keys are counted against the models (" + std::to_string(c.modelHits[2]) + " of 1,000 would be held at 64 MB)");
        Check(c.decoded == 999, "and every frame is decoded");
        engine.Interval();
        Check(Heard("xma cache: the last ") && Heard("1000 frames keyed; with a cache of 4, 16 and 64 MB"), "the line says what each size would have held");
        Check(Heard("xma cache: off: the keys of the decoded frames are counted against caches of 4, 16 and 64 MB"), "the start line says what runs");
        const std::string line = Describe("", 10.0, c, Mode::kOn, engine.Held(), engine.CacheBytes());
        Check(line.find("frames served") != std::string::npos && line.find("decoding saved") != std::string::npos && line.find("MB, ") != std::string::npos, "with a cache: served, held, decoding saved");
    }
}

int main()
{
    native_check::detail::Sink() = Hear;
    Hashing();
    Caching();
    Serving();
    Turn();
    LongRuns();
    Lines();
    std::printf("xma cache: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
