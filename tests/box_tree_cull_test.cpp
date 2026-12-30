// The walk of a map's tree of boxes (runtime/box_tree_cull.h) against the
// engine's own way of it, written here a plane at a time as its code has it:
// made-up maps and views, and the same bytes set in each.
#include "box_tree_cull.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
    constexpr uint32_t kAt = 0x40000000, kThread = kAt + 0x100, kThreadsOwn = kAt + 0x140, kWorld = kAt + 0x200;
    constexpr box_tree::Layout kLayout{ kAt + 0x80, kAt + 0x90, 16, 20, 64 };

    int g_failures = 0;
    void Expect(bool held, const char* what, unsigned map)
    {
        if (held) return;
        std::printf("FAILED (map %u): %s\n", map, what);
        ++g_failures;
    }

    // Big-endian memory from kAt up.
    struct Map
    {
        std::vector<uint8_t> bytes = std::vector<uint8_t>(0x400);
        uint32_t root = 0, list = 0, planes = 0, surfaces = 0, models = 0;
        uint32_t surfacesSeen = 0, modelsSeen = 0;

        uint32_t Room(uint32_t size, uint32_t offset = 0)
        {
            bytes.resize((bytes.size() + 15) & ~size_t(15));
            const uint32_t at = uint32_t(bytes.size()) + offset;
            bytes.resize(at + size);
            return kAt + at;
        }
        void Put8(uint32_t at, uint32_t v) { bytes.at(at - kAt) = uint8_t(v); }
        void Put16(uint32_t at, uint32_t v) { Put8(at, v >> 8); Put8(at + 1, v); }
        void Put32(uint32_t at, uint32_t v) { Put16(at, v >> 16); Put16(at + 2, v); }
        void PutF(uint32_t at, float v) { uint32_t b; std::memcpy(&b, &v, 4); Put32(at, b); }
        uint32_t Get16(uint32_t at) const { return uint32_t(bytes.at(at - kAt)) << 8 | bytes.at(at - kAt + 1); }
        uint32_t Get32(uint32_t at) const { return Get16(at) << 16 | Get16(at + 2); }
        float GetF(uint32_t at) const { const uint32_t b = Get32(at); float v; std::memcpy(&v, &b, 4); return v; }
    };

    struct Host
    {
        Map* map;
        uint32_t Load16(uint32_t a) const { return map->Get16(a); }
        uint32_t Load32(uint32_t a) const { return map->Get32(a); }
        const uint8_t* At(uint32_t a) const { return map->bytes.data() + (a - kAt); }
        void See(uint32_t a) const { map->Put8(a, 1); }
    };

    // The engine's: every box against every plane left, one after another.
    struct Engine
    {
        Map& m;
        uint32_t world = m.Get32(kLayout.world), light = m.Get32(kLayout.light);

        float Along(uint32_t plane, uint32_t box, float side) const
        {
            float at[3];
            for (int i = 0; i < 3; ++i) at[i] = side * m.GetF(box + 12 + 4 * i) * m.GetF(plane + 16 + 4 * i) + m.GetF(box + 4 * i);
            return (m.GetF(plane) * at[0] + m.GetF(plane + 4) * at[1]) + (m.GetF(plane + 8) * at[2] + m.GetF(plane + 12));
        }
        bool Outside(const std::vector<uint32_t>& planes, uint32_t box) const
        {
            float least = 1.0f;
            for (uint32_t p : planes) least = std::min(least, Along(p, box, 1.0f));
            return least <= 0.0f;
        }
        void Items(uint32_t node, const std::vector<uint32_t>& planes)
        {
            for (uint32_t i = 0; i < m.Get16(node + 30); ++i)
            {
                const uint32_t s = m.Get16(m.Get32(node + 32) + 2 * i);
                const uint32_t its = m.Get16(m.Get32(world + 88) + 48 * s + 34) >> 12 & 3;
                if (its && its != light) continue;
                if (!Outside(planes, m.Get32(world + 76) + 36 * s)) m.Put8(m.Get32(kThreadsOwn + 16) + s, 1);
            }
            for (uint32_t i = 0; i < m.Get16(node + 40); ++i)
            {
                const uint32_t s = m.Get32(m.Get32(world + 72) + 4 * (m.Get32(node + 36) + i));
                if (!Outside(planes, m.Get32(world + 84) + 32 * s)) m.Put8(m.Get32(kThreadsOwn + 20) + s, 1);
            }
        }
        void Node(uint32_t node, const std::vector<uint32_t>& planes)
        {
            if (Outside(planes, node)) return;
            std::vector<uint32_t> left;
            for (uint32_t p : planes) if (Along(p, node, -1.0f) < 0.0f) left.push_back(p);
            const uint32_t children = m.Get16(node + 28);
            if (left.empty() || !children) return Items(node, left);
            for (uint32_t i = 0; i < children; ++i) Node(node + m.Get32(node + 24) + 44 * i, left);
        }
    };

    // A map of boxes in boxes, its items in the leaves and in the ranges of
    // every node above them, and a view of `planes` planes.
    struct Builder
    {
        std::mt19937 random;
        Map m;
        struct Bounds { float centre[3], half[3]; };
        std::vector<Bounds> surfaces, models;
        std::vector<uint32_t> surfaceOrder, modelOrder;

        explicit Builder(unsigned seed) : random(seed) {}
        float Real(float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); }
        uint32_t Whole(uint32_t a, uint32_t b) { return std::uniform_int_distribution<uint32_t>(a, b)(random); }

        Bounds Within(const Bounds& b, float share)
        {
            Bounds r;
            for (int i = 0; i < 3; ++i)
            {
                r.half[i] = b.half[i] * Real(share * 0.3f, share);
                r.centre[i] = b.centre[i] + Real(-1, 1) * (b.half[i] - r.half[i]);
            }
            return r;
        }
        void PutBounds(uint32_t at, const Bounds& b)
        {
            for (int i = 0; i < 3; ++i) { m.PutF(at + 4 * i, b.centre[i]); m.PutF(at + 12 + 4 * i, b.half[i]); }
        }
        void Node(uint32_t at, const Bounds& b, unsigned depth, uint32_t indices, unsigned wide)
        {
            const uint32_t surface = uint32_t(surfaces.size()), model = uint32_t(models.size());
            PutBounds(at, b);
            if (depth)
            {
                const uint32_t children = wide ? wide : Whole(2, 5), first = m.Room(44 * children, 4 * Whole(0, 3));
                m.Put16(at + 28, children);
                m.Put32(at + 24, first - at);
                for (uint32_t i = 0; i < children; ++i)
                    Node(first + 44 * i, Within(b, 0.8f), wide || Whole(0, 5) ? depth - 1 : 0, indices, wide);
            }
            else
            {
                // A surface's number has 16 bits.
                const uint32_t most = wide ? 1 : 9;
                for (uint32_t i = Whole(0, most); i; --i) surfaces.push_back(Within(b, 0.5f));
                for (uint32_t i = Whole(0, most); i; --i) models.push_back(Within(b, 0.5f));
            }
            m.Put16(at + 30, uint32_t(surfaces.size()) - surface);
            m.Put32(at + 32, indices + 2 * surface);
            m.Put32(at + 36, model);
            m.Put16(at + 40, uint32_t(models.size()) - model);
        }

        Map Build(unsigned planes, unsigned depth, unsigned wide)
        {
            constexpr uint32_t kItems = 60000;
            const uint32_t indices = m.Room(2 * kItems), modelIndices = m.Room(4 * kItems);
            m.root = m.Room(44, 4);
            const Bounds whole{ { 10, -20, 5 }, { 1000, 900, 300 } };
            Node(m.root, whole, depth, indices, wide);
            m.surfaces = uint32_t(surfaces.size());
            m.models = uint32_t(models.size());
            surfaceOrder.resize(m.surfaces);
            modelOrder.resize(m.models);
            for (uint32_t i = 0; i < m.surfaces; ++i) surfaceOrder[i] = i;
            for (uint32_t i = 0; i < m.models; ++i) modelOrder[i] = i;
            std::shuffle(surfaceOrder.begin(), surfaceOrder.end(), random);
            std::shuffle(modelOrder.begin(), modelOrder.end(), random);

            const uint32_t boxes = m.Room(36 * m.surfaces + 32), records = m.Room(48 * m.surfaces + 48),
                           modelBoxes = m.Room(32 * m.models + 32);
            m.surfacesSeen = m.Room(m.surfaces + 1);
            m.modelsSeen = m.Room(m.models + 1);
            for (uint32_t i = 0; i < m.surfaces; ++i)
            {
                const uint32_t s = surfaceOrder[i];
                m.Put16(indices + 2 * i, s);
                PutBounds(boxes + 36 * s, surfaces[i]);
                m.Put16(records + 48 * s + 34, Whole(0, 1) ? Whole(0, 0xFFFF) : 0x0FFF);
                m.Put8(m.surfacesSeen + s, Whole(0, 9) == 0 ? 1 : 0);
            }
            for (uint32_t i = 0; i < m.models; ++i)
            {
                const uint32_t s = modelOrder[i];
                m.Put32(modelIndices + 4 * i, s);
                PutBounds(modelBoxes + 32 * s, models[i]);
                m.Put8(m.modelsSeen + s, Whole(0, 9) == 0 ? 1 : 0);
            }

            m.list = m.Room(68);
            m.planes = planes;
            for (uint32_t i = 0; i < planes; ++i)
            {
                float n[3] = { Real(-1, 1), Real(-1, 1), Real(-1, 1) };
                if (Whole(0, 3) == 0) n[Whole(0, 2)] = 0.0f;
                const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]) + 1e-6f;
                float away = Real(-100, 600);
                const uint32_t plane = m.Room(32);
                for (int c = 0; c < 3; ++c)
                {
                    m.PutF(plane + 4 * c, n[c] / length);
                    m.PutF(plane + 16 + 4 * c, n[c] >= 0 ? 1.0f : -1.0f);
                }
                // Some touch a box's corner, where the last bit of the sum decides.
                if (m.surfaces && Whole(0, 1))
                {
                    const Bounds& b = surfaces[Whole(0, m.surfaces - 1)];
                    float at[3];
                    for (int c = 0; c < 3; ++c) at[c] = b.half[c] * m.GetF(plane + 16 + 4 * c) + b.centre[c];
                    away = -((m.GetF(plane) * at[0] + m.GetF(plane + 4) * at[1]) + m.GetF(plane + 8) * at[2]);
                }
                m.PutF(plane + 12, away);
                m.Put32(m.list + 4 * i, plane);
            }
            m.Put32(m.list + 64, planes);

            m.Put32(kLayout.world, kWorld);
            m.Put32(kLayout.light, Whole(0, 3));
            m.Put32(kThread, kThreadsOwn);
            m.Put32(kThreadsOwn + 16, m.surfacesSeen);
            m.Put32(kThreadsOwn + 20, m.modelsSeen);
            m.Put32(kWorld + 72, modelIndices);
            m.Put32(kWorld + 76, boxes);
            m.Put32(kWorld + 84, modelBoxes);
            m.Put32(kWorld + 88, records);
            return m;
        }
    };

    Map Made(unsigned map)
    {
        // Every twentieth has nodes of thirty children, more than the walk's
        // own stack holds.
        const bool wide = map % 20 == 19;
        return Builder(map).Build(map % 17, wide ? 3 : map % 6, wide ? 30 : 0);
    }
}

#ifndef BOX_TREE_CULL_TEST_AS_HEADER
int main()
{
    uint64_t seen = 0, items = 0;
    for (unsigned map = 0; map < 400; ++map)
    {
        const Map made = Made(map);
        Map engines = made, ours = made;
        std::vector<uint32_t> planes;
        for (uint32_t i = 0; i < made.planes; ++i) planes.push_back(made.Get32(made.list + 4 * i));
        Engine{ engines }.Node(made.root, planes);

        box_tree::Walk<Host> walk(Host{ &ours }, kLayout, kThread);
        Expect(walk.Planes(made.list, made.planes), "the planes are taken", map);
        walk.From(made.root);
        Expect(ours.bytes == engines.bytes, "the same surfaces and models are seen", map);

        for (uint32_t i = 0; i < made.surfaces + made.models; ++i)
        {
            const uint32_t at = i < made.surfaces ? made.surfacesSeen + i : made.modelsSeen + i - made.surfaces;
            seen += ours.bytes[at - kAt];
            ++items;
        }
        Expect(!walk.Planes(made.list, box_tree::kMostPlanes + 1), "a longer list is left to the engine", map);
    }
    // A test of maps that are all seen or all hidden would say nothing.
    Expect(seen > items / 10 && seen < items * 9 / 10, "some are seen and some are not", 0);
    if (!g_failures) std::printf("box tree cull: ok (%llu of %llu seen)\n", (unsigned long long)seen, (unsigned long long)items);
    return g_failures ? 1 : 0;
}
#endif
