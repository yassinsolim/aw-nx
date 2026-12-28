// runtime/apu/decoder_pool.h: a sound gets a decoder of its own kind or none, and
// two sounds never share one, whichever threads take and give them.
#include "apu/decoder_pool.h"

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

namespace
{
    int g_failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); g_failures++; } } while (false)

    struct Decoder
    {
        size_t kind = 0;
        std::atomic<int> users{ 0 };
    };

    void Kinds()
    {
        apu::DecoderPool<Decoder, 8> pool;
        Decoder mono, stereo;
        CHECK(pool.Take(0) == nullptr);
        pool.Give(6, &mono);
        pool.Give(7, &stereo);
        CHECK(pool.Take(5) == nullptr);
        CHECK(pool.Take(7) == &stereo);
        CHECK(pool.Take(7) == nullptr);     // taken: another sound has to open one
        CHECK(pool.Take(6) == &mono);
    }

    void NeverShared()
    {
        constexpr size_t kKinds = 2;
        apu::DecoderPool<Decoder, kKinds> pool;
        std::vector<Decoder> decoders(6);
        for (size_t i = 0; i < decoders.size(); i++)
        {
            decoders[i].kind = i % kKinds;
            pool.Give(decoders[i].kind, &decoders[i]);
        }
        std::atomic<int> shared{ 0 }, wrong{ 0 };
        std::vector<std::thread> threads;
        for (size_t t = 0; t < 4; t++)
            threads.emplace_back([&, t]
            {
                for (size_t i = 0; i < 20000; i++)
                {
                    const size_t kind = (i + t) % kKinds;
                    Decoder* d = pool.Take(kind);
                    if (!d) continue;
                    if (d->kind != kind) wrong++;
                    if (d->users.fetch_add(1) != 0) shared++;
                    d->users.fetch_sub(1);
                    pool.Give(kind, d);
                }
            });
        for (std::thread& t : threads) t.join();
        CHECK(shared == 0);
        CHECK(wrong == 0);
        size_t left = 0;
        for (size_t kind = 0; kind < kKinds; kind++) while (pool.Take(kind)) left++;
        CHECK(left == decoders.size());
    }
}

int main()
{
    Kinds();
    NeverShared();
    if (g_failures) return 1;
    std::printf("decoder pool: ok\n");
    return 0;
}
