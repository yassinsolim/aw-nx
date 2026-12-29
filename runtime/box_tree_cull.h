#pragma once
// Advanced Warfare's walk of a map's tree of boxes for one view: which of its
// surfaces and fixed models are inside every plane of the view
// (box_tree_cull.cpp has the hook; this is the walk without the runtime).
//
// What the engine does, and this with it: a node's box is outside when its
// corner farthest along a plane is not in front of it, and then nothing under
// the node is looked at. Planes the whole box is in front of are not asked
// again below it; when none is left, everything under the node is seen. At a
// leaf each item's own box is asked. The answer is one byte an item, set to 1
// when it is seen and never cleared here, so an item already seen for another
// view is passed over, and the order of the walk does not show.
//
// The engine copies the list of planes left at every node and works through
// it a plane at a time from memory. Here the planes are turned once into
// groups of four, and what is left is a bit a plane. The sums are the
// engine's own, in its order and rounded where it rounds (compile without
// contraction, -ffp-contract=off), so the same bytes are set.
#include <cstdint>
#include <cstring>

namespace box_tree
{
    // Where an executable keeps what the walk reads.
    struct Layout
    {
        uint32_t world;         // the pointer to the map's geometry
        uint32_t light;         // the light the walk is for
        uint32_t surfacesSeen;  // in the thread's own data: the pointer to a byte a surface
        uint32_t modelsSeen;    // and to a byte a fixed model
        uint32_t planeCount;    // from the list of planes: how many it has
    };

    inline constexpr unsigned kMostPlanes = 32;

    typedef float F4 __attribute__((vector_size(16)));
    typedef int32_t I4 __attribute__((vector_size(16)));
    typedef uint8_t B16 __attribute__((vector_size(16)));

    // Four planes, a component to a row, and the same with every sign taken
    // as the engine takes it for the corner farthest along the plane.
    struct Group
    {
        F4 x, y, z, w;
        F4 signX, signY, signZ;
    };

    struct Box { F4 x, y, z, halfX, halfY, halfZ; };

    inline bool Any(I4 v)
    {
        uint64_t half[2];
        std::memcpy(half, &v, sizeof half);
        return (half[0] | half[1]) != 0;
    }

    // Three big-endian floats and three more: a centre and its half extents.
    // Reads those 24 bytes and no others.
    inline Box LoadBox(const uint8_t* at)
    {
        B16 a, b;
        std::memcpy(&a, at, 16);
        std::memcpy(&b, at + 8, 16);
        const F4 first = (F4)__builtin_shufflevector(a, a, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
        const F4 second = (F4)__builtin_shufflevector(b, b, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
        return { __builtin_shufflevector(first, first, 0, 0, 0, 0), __builtin_shufflevector(first, first, 1, 1, 1, 1),
                 __builtin_shufflevector(first, first, 2, 2, 2, 2), __builtin_shufflevector(first, first, 3, 3, 3, 3),
                 __builtin_shufflevector(second, second, 2, 2, 2, 2), __builtin_shufflevector(second, second, 3, 3, 3, 3) };
    }

    // The planes a node still has to be asked about, four bits a group.
    struct Left
    {
        I4 lanes[kMostPlanes / 4];
        unsigned group[kMostPlanes / 4];
        unsigned groups = 0;

        explicit Left(uint32_t bits)
        {
            const I4 bit = { 1, 2, 4, 8 };
            for (unsigned g = 0; bits; ++g, bits >>= 4)
            {
                if (!(bits & 15)) continue;
                const int32_t four = int32_t(bits & 15);
                lanes[groups] = (I4{ four, four, four, four } & bit) != 0;
                group[groups++] = g;
            }
        }
    };

    // How far along four planes a box's corner is: the farthest with a sign of
    // 1, the nearest with the half extents negated.
    inline F4 Along(const Group& p, F4 x, F4 y, F4 z)
    {
        return (p.x * x + p.y * y) + (p.z * z + p.w);
    }

    inline bool Outside(const Group* planes, const Left& left, const Box& box)
    {
        for (unsigned i = 0; i < left.groups; ++i)
        {
            const Group& p = planes[left.group[i]];
            const F4 most = Along(p, p.signX * box.halfX + box.x, p.signY * box.halfY + box.y, p.signZ * box.halfZ + box.z);
            if (Any((most <= 0.0f) & left.lanes[i])) return true;
        }
        return false;
    }

    // Memory: Load16(address), Load32(address), At(address) -> const uint8_t*
    // and See(address), which stores the 1.
    template<class Memory>
    class Walk
    {
    public:
        Walk(Memory memory, const Layout& layout, uint32_t thread) : m(memory)
        {
            const uint32_t world = m.Load32(layout.world);
            light = m.Load32(layout.light);
            const uint32_t own = m.Load32(thread);
            surfacesSeen = m.Load32(own + layout.surfacesSeen);
            modelsSeen = m.Load32(own + layout.modelsSeen);
            modelList = m.Load32(world + 72);
            surfaceBoxes = m.Load32(world + 76);
            modelBoxes = m.Load32(world + 84);
            surfaces = m.Load32(world + 88);
        }

        // False, with nothing done, for a list longer than this keeps.
        bool Planes(uint32_t list, uint32_t count)
        {
            if (count > kMostPlanes) return false;
            float rows[kMostPlanes / 4][7][4] = {};
            for (uint32_t i = 0; i < count; ++i)
            {
                // The plane, and 1 or -1 for each of its first three signs.
                const uint32_t plane = m.Load32(list + 4 * i);
                for (unsigned r = 0; r < 7; ++r)
                {
                    const uint32_t bits = m.Load32(plane + 4 * r);
                    std::memcpy(&rows[i / 4][r][i % 4], &bits, 4);
                }
            }
            std::memcpy(planes, rows, sizeof planes);
            all = count == 32 ? ~0u : (1u << count) - 1;
            return true;
        }

        void From(uint32_t root) { From(root, all); }

    private:
        static constexpr uint32_t kNode = 44, kSurfaceBox = 36, kSurface = 48, kModelBox = 32;
        // How many items ahead a list's boxes are fetched.
        static constexpr uint32_t kAhead = 4;

        void From(uint32_t root, uint32_t bits)
        {
            struct Entry { uint32_t node, bits; } stack[64];
            unsigned depth = 0;
            stack[depth++] = { root, bits };
            while (depth)
            {
                const Entry e = stack[--depth];
                const Left left(e.bits);
                const Box box = LoadBox(m.At(e.node));
                if (Outside(planes, left, box)) continue;
                const uint32_t below = Crossed(left, box);
                if (!below) { Everything(e.node); continue; }
                const uint32_t children = m.Load16(e.node + 28);
                if (!children) { Leaf(e.node, below); continue; }
                const uint32_t first = e.node + m.Load32(e.node + 24);
                if (children > 64 - depth)
                {
                    for (uint32_t i = 0; i < children; ++i) From(first + i * kNode, below);
                    continue;
                }
                for (uint32_t i = children; i--;) stack[depth++] = { first + i * kNode, below };
            }
        }

        // The planes some of the box is behind.
        uint32_t Crossed(const Left& left, const Box& box) const
        {
            uint32_t bits = 0;
            for (unsigned i = 0; i < left.groups; ++i)
            {
                const Group& p = planes[left.group[i]];
                const F4 least = Along(p, p.signX * -box.halfX + box.x, p.signY * -box.halfY + box.y,
                                       p.signZ * -box.halfZ + box.z);
                const I4 behind = (least < 0.0f) & left.lanes[i] & I4{ 1, 2, 4, 8 };
                bits |= uint32_t(behind[0] | behind[1] | behind[2] | behind[3]) << (4 * left.group[i]);
            }
            return bits;
        }

        // A surface lit by one light is drawn for that light alone.
        bool ForAnotherLight(uint32_t surface) const
        {
            const uint32_t its = (m.Load16(surfaces + surface * kSurface + 34) >> 12) & 3;
            return its && its != light;
        }

        void Everything(uint32_t node)
        {
            const uint32_t list = m.Load32(node + 32), count = m.Load16(node + 30);
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t surface = m.Load16(list + 2 * i);
                if (*m.At(surfacesSeen + surface) || ForAnotherLight(surface)) continue;
                m.See(surfacesSeen + surface);
            }
            const uint32_t models = modelList + 4 * m.Load32(node + 36), modelCount = m.Load16(node + 40);
            for (uint32_t i = 0; i < modelCount; ++i)
            {
                const uint32_t seen = modelsSeen + m.Load32(models + 4 * i);
                if (!*m.At(seen)) m.See(seen);
            }
        }

        void Leaf(uint32_t node, uint32_t bits)
        {
            const Left left(bits);
            const uint32_t list = m.Load32(node + 32), count = m.Load16(node + 30);
            for (uint32_t i = 0; i < count; ++i)
            {
                if (i + kAhead < count)
                    __builtin_prefetch(m.At(surfaceBoxes + m.Load16(list + 2 * (i + kAhead)) * kSurfaceBox));
                const uint32_t surface = m.Load16(list + 2 * i);
                if (*m.At(surfacesSeen + surface) || ForAnotherLight(surface)) continue;
                if (!Outside(planes, left, LoadBox(m.At(surfaceBoxes + surface * kSurfaceBox))))
                    m.See(surfacesSeen + surface);
            }
            const uint32_t models = modelList + 4 * m.Load32(node + 36), modelCount = m.Load16(node + 40);
            for (uint32_t i = 0; i < modelCount; ++i)
            {
                if (i + kAhead < modelCount)
                    __builtin_prefetch(m.At(modelBoxes + m.Load32(models + 4 * (i + kAhead)) * kModelBox));
                const uint32_t model = m.Load32(models + 4 * i);
                if (*m.At(modelsSeen + model)) continue;
                if (!Outside(planes, left, LoadBox(m.At(modelBoxes + model * kModelBox)))) m.See(modelsSeen + model);
            }
        }

        Memory m;
        Group planes[kMostPlanes / 4];
        uint32_t all = 0, light, surfacesSeen, modelsSeen, modelList, surfaceBoxes, modelBoxes, surfaces;
    };
}
