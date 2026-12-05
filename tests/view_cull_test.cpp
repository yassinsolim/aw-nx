// MW2_VIEW_CULL's arithmetic (runtime/gpu/view_cull.cpp) against vertex programs
// run another way: tests/data/view_cull.vectors is tools/view_cull_vectors.py's
// output, programs put together there in the microcode's own encoding (none a
// title's), each with its constants, vertices as a console holds them, and the
// position tools/xenos_vertex_eval.py gave each vertex in 32-bit arithmetic.
//
//   which   a program whose position is affine in one fetched element is taken,
//           with that element; one whose position is a product of fetched
//           values, an absolute value, a fraction, of two elements, under a
//           predicate or relative addressing is refused
//   rows    the cull's rows give the evaluator's x, y and w at every vertex to
//           within the cull's own bound
//   slice   the rows by the instructions the position hears of alone are the
//           whole program's, to the byte
//   key     changing any one constant or boolean changes the rows only if it
//           changes the key; one position code in two programs has one key
//           and one set of rows
//   out     a run of vertices the evaluator puts beyond one plane, by twice the
//           bound, is left out, every vertex of it looked at, and says its
//           box; a box is never said to be beyond a plane that a vertex in
//           it is not beyond, and the box of one vertex says what the vertex
//           does
//   kept    the same run with one vertex inside every plane is kept, the scan
//           stopping at that vertex, and the vertices the scan names show it
//           in view again; two vertices beyond planes of their own keep a run
//           across the view
//   window  the lowest and the highest vertex a list of indices names, 16 and
//           32 bits wide, every length up to 70 and one of 3,000; a list with
//           the restart index in it has none
//   margin  a vertex beyond a plane by less than the bound keeps its run
#include "../runtime/gpu/view_cull.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    int g_failed = 0, g_checks = 0;
    void Check(bool ok, const std::string& name, const char* what)
    {
        g_checks++;
        if (ok) return;
        g_failed++;
        std::printf("FAILED %s: %s\n", name.c_str(), what);
    }

    struct Vertex
    {
        std::vector<uint8_t> bytes;
        double x = 0, y = 0, w = 0;
    };
    struct Case
    {
        std::string name;
        bool usable = false;
        std::vector<uint32_t> words;
        float constants[256][4];
        uint32_t booleans[8];
        gpu::view_cull::Element element;
        uint32_t endian = 0;
        std::vector<Vertex> vertices;
    };

    // The five planes' sides of a position: positive is beyond.
    void Sides(double x, double y, double w, double out[5])
    {
        out[0] = -x - w;
        out[1] = x - w;
        out[2] = -y - w;
        out[3] = y - w;
        out[4] = -w;
    }
}

int main(int argc, char** argv)
{
#ifndef VIEW_CULL_VECTORS
#define VIEW_CULL_VECTORS "tests/data/view_cull.vectors"
#endif
    const char* path = argc > 1 ? argv[1] : VIEW_CULL_VECTORS;
    std::ifstream file(path);
    if (!file) { std::printf("view-cull-test: cannot read %s\n", path); return 1; }

    std::vector<Case> cases;
    std::string line;
    while (std::getline(file, line))
    {
        std::istringstream in(line);
        std::string word;
        in >> word;
        if (word == "case")
        {
            cases.emplace_back();
            Case& c = cases.back();
            std::string kind;
            in >> c.name >> kind;
            c.usable = kind == "usable";
            std::memset(c.constants, 0, sizeof c.constants);
            std::memset(c.booleans, 0, sizeof c.booleans);
            continue;
        }
        if (cases.empty()) continue;
        Case& c = cases.back();
        if (word == "words")
        {
            size_t count = 0;
            in >> count;
            for (size_t i = 0; i < count; i++)
            {
                std::string hex;
                in >> hex;
                c.words.push_back(uint32_t(std::strtoul(hex.c_str(), nullptr, 16)));
            }
        }
        else if (word == "c")
        {
            uint32_t index = 0;
            in >> index;
            for (float& value : c.constants[index & 255]) in >> value;
        }
        else if (word == "booleans")
        {
            std::string hex;
            in >> hex;
            c.booleans[0] = uint32_t(std::strtoul(hex.c_str(), nullptr, 16));
        }
        else if (word == "element")
        {
            int isSigned = 0, isInteger = 0;
            in >> c.element.slot >> c.element.stride >> c.element.offset >> c.element.format >> isSigned >> isInteger >>
                c.element.count;
            c.element.isSigned = isSigned != 0;
            c.element.isInteger = isInteger != 0;
        }
        else if (word == "vertices")
        {
            uint32_t count = 0, stride = 0;
            in >> count >> stride >> c.endian;
        }
        else if (word == "v")
        {
            Vertex v;
            std::string hex;
            in >> hex >> v.x >> v.y >> v.w;
            for (size_t i = 0; i + 1 < hex.size(); i += 2)
                v.bytes.push_back(uint8_t(std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16)));
            c.vertices.push_back(v);
        }
    }

    int usable = 0, refused = 0, rows = 0, out = 0, kept = 0, across = 0, boxes = 0;
    struct Made { std::string name; gpu::view_cull::Key key; gpu::view_cull::Map map; };
    std::vector<Made> made;
    for (const Case& c : cases)
    {
        const gpu::view_cull::ProgramPtr program = gpu::view_cull::Analyse(c.words.data(), c.words.size());
        const bool taken = gpu::view_cull::Usable(*program);
        Check(taken == c.usable, c.name, c.usable ? "refused, and its position is affine in one element"
                                                  : "taken, and its position is not affine in one element");
        if (!c.usable)
        {
            Check(gpu::view_cull::Refused(*program)[0] != 0, c.name, "refused without a reason");
            refused++;
            gpu::view_cull::Map none;
            Check(!gpu::view_cull::MapFor(*program, &c.constants[0][0], c.booleans, none), c.name,
                  "rows for a program that is refused");
            continue;
        }
        if (!taken) continue;
        usable++;
        const gpu::view_cull::Element& element = gpu::view_cull::ElementOf(*program);
        Check(element.slot == c.element.slot && element.stride == c.element.stride && element.offset == c.element.offset &&
              element.format == c.element.format && element.isSigned == c.element.isSigned &&
              element.isInteger == c.element.isInteger && element.count == c.element.count,
              c.name, "another element than the position's");
        gpu::view_cull::Map map;
        if (!gpu::view_cull::MapFor(*program, &c.constants[0][0], c.booleans, map))
        {
            Check(false, c.name, "no rows");
            continue;
        }

        // slice: the rows by the position's instructions alone are the rows
        // by the whole program, to the byte.
        gpu::view_cull::Map whole;
        Check(gpu::view_cull::MapForWhole(*program, &c.constants[0][0], c.booleans, whole) &&
              std::memcmp(&whole, &map, sizeof map) == 0, c.name,
              "the rows by the position's instructions alone are not the whole program's");

        // key: a constant or a boolean changed changes the rows only if it
        // changes the key (each of the 256 constants, the first 64 booleans).
        gpu::view_cull::Key key;
        if (!gpu::view_cull::KeyFor(*program, &c.constants[0][0], c.booleans, key))
            Check(false, c.name, "no key");
        else
        {
            made.push_back({ c.name, key, map });
            const auto same = [&](const gpu::view_cull::Key& other) {
                return other.slice == key.slice && other.count == key.count &&
                       std::memcmp(other.words, key.words, key.count * 4) == 0;
            };
            static float constants[256][4];
            uint32_t booleans[8];
            std::memcpy(constants, c.constants, sizeof constants);
            std::memcpy(booleans, c.booleans, sizeof booleans);
            bool sound = true;
            int changed = 0;
            const auto ask = [&] {
                gpu::view_cull::Key other;
                gpu::view_cull::Map rowsNow;
                const bool keyed = gpu::view_cull::KeyFor(*program, &constants[0][0], booleans, other);
                const bool mapped = gpu::view_cull::MapForWhole(*program, &constants[0][0], booleans, rowsNow);
                if (keyed && same(other)) sound = sound && mapped && std::memcmp(&rowsNow, &map, sizeof map) == 0;
                else changed++;
            };
            for (int reg = 0; reg < 256; reg++)
            {
                for (float& value : constants[reg]) value = value * 1.25f + 0.75f;
                ask();
                std::memcpy(constants[reg], c.constants[reg], sizeof constants[reg]);
            }
            for (int bit = 0; bit < 64; bit++)
            {
                booleans[bit / 32] ^= 1u << (bit % 32);
                ask();
                booleans[bit / 32] ^= 1u << (bit % 32);
            }
            Check(sound, c.name, "a constant or a boolean the key does not hold changes the rows");
            Check(changed >= 3 && changed <= 40, c.name, "the key holds none of the constants, or most of them");
        }

        // rows: every vertex's position within the bound, and the bound a
        // small share of what it bounds.
        const size_t stride = size_t(element.stride) * 4, at = size_t(element.offset) * 4;
        std::vector<double> bound(c.vertices.size());
        bool within = true, tight = true;
        for (size_t v = 0; v < c.vertices.size(); v++)
        {
            float got[4];
            const Vertex& vertex = c.vertices[v];
            if (vertex.bytes.size() != stride ||
                !gpu::view_cull::PositionOf(map, element, vertex.bytes.data() + at, c.endian, got))
            {
                within = false;
                continue;
            }
            bound[v] = got[3];
            within = within && std::fabs(got[0] - vertex.x) <= got[3] && std::fabs(got[1] - vertex.y) <= got[3] &&
                     std::fabs(got[2] - vertex.w) <= got[3];
            tight = tight && got[3] >= 0.0f && got[3] <= 0.01 * (std::fabs(vertex.x) + std::fabs(vertex.y) +
                                                                   std::fabs(vertex.w)) + 64.0;
        }
        Check(within, c.name, "a row is further from the program's own number than its bound");
        Check(tight, c.name, "a bound too wide to leave anything out by");
        rows++;

        // The planes each vertex is beyond; a box of that one vertex says
        // the same.
        std::vector<uint32_t> planes(c.vertices.size());
        bool point = true;
        for (size_t v = 0; v < c.vertices.size(); v++)
        {
            float e[4] = {};
            gpu::view_cull::Decode(element, c.vertices[v].bytes.data() + at, c.endian, e);
            planes[v] = gpu::view_cull::Beyond(map, element.count, e);
            gpu::view_cull::Box one{};
            for (uint32_t i = 0; i < element.count; i++) one.low[i] = one.high[i] = e[i];
            point = point && gpu::view_cull::BoxBeyond(map, element.count, one) == planes[v];
            boxes += planes[v] != 0;
        }
        Check(point, c.name, "the box of one vertex is not beyond the planes the vertex is");

        // out and kept, a plane at a time.
        int inside = -1;
        for (size_t v = 0; v < c.vertices.size() && inside < 0; v++)
        {
            double side[5];
            Sides(c.vertices[v].x, c.vertices[v].y, c.vertices[v].w, side);
            bool all = true;
            for (double s : side) all = all && s < -2.0 * bound[v];
            if (all) inside = int(v);
        }
        for (int plane = 0; plane < 5; plane++)
        {
            std::vector<uint8_t> run;
            std::vector<size_t> members;
            uint32_t count = 0;
            for (size_t v = 0; v < c.vertices.size(); v++)
            {
                double side[5];
                Sides(c.vertices[v].x, c.vertices[v].y, c.vertices[v].w, side);
                if (side[plane] <= 2.0 * bound[v]) continue;
                run.insert(run.end(), c.vertices[v].bytes.begin(), c.vertices[v].bytes.end());
                members.push_back(v);
                count++;
            }
            if (count < 2) continue;
            gpu::view_cull::Found found;
            Check(gpu::view_cull::AllOutside(map, element, run.data() + at, count, c.endian, found) &&
                  found.scanned == count, c.name, "a run beyond one plane is not left out");
            // Its box is the run's, and no vertex of the run is this side
            // of a plane the box is said to be beyond.
            gpu::view_cull::Box box{};
            for (uint32_t n = 0; n < count; n++)
            {
                float e[4] = {};
                gpu::view_cull::Decode(element, run.data() + at + n * stride, c.endian, e);
                for (uint32_t i = 0; i < element.count; i++)
                {
                    box.low[i] = !n || e[i] < box.low[i] ? e[i] : box.low[i];
                    box.high[i] = !n || e[i] > box.high[i] ? e[i] : box.high[i];
                }
            }
            Check(found.boxed && std::memcmp(found.box.low, box.low, element.count * 4) == 0 &&
                  std::memcmp(found.box.high, box.high, element.count * 4) == 0, c.name,
                  "a run left out does not say its box");
            const uint32_t beyondBox = gpu::view_cull::BoxBeyond(map, element.count, box);
            bool holds = true;
            for (const size_t v : members) holds = holds && (planes[v] & beyondBox) == beyondBox;
            Check(holds, c.name, "a box is said to be beyond a plane that a vertex in it is not beyond");
            out++;
            if (inside < 0) continue;
            // The vertex inside put in the run's middle: the scan stops
            // there, and the vertices it names show the run in view.
            const uint32_t place = count / 2;
            run.insert(run.begin() + ptrdiff_t(place * stride), c.vertices[size_t(inside)].bytes.begin(),
                       c.vertices[size_t(inside)].bytes.end());
            Check(!gpu::view_cull::AllOutside(map, element, run.data() + at, count + 1, c.endian, found) &&
                  found.scanned == place + 1, c.name, "a run with a vertex inside every plane is left out");
            uint32_t beyond = 31;
            bool ordered = found.witnessCount >= 1 && found.witnessCount <= 5;
            for (uint32_t i = 0; i < found.witnessCount && ordered; i++)
            {
                ordered = found.witnesses[i] < found.scanned && (!i || found.witnesses[i] > found.witnesses[i - 1]);
                float e[4] = {};
                gpu::view_cull::Decode(element, run.data() + at + found.witnesses[i] * stride, c.endian, e);
                beyond &= gpu::view_cull::Beyond(map, element.count, e);
            }
            Check(ordered && !beyond, c.name, "the vertices a kept run names do not show it in view");
            kept++;
        }
        // Two vertices beyond planes of their own and none in common: a run
        // across the view, kept by the two of them.
        for (size_t a = 0; a < c.vertices.size(); a++)
        {
            size_t b = a + 1;
            while (b < c.vertices.size() && !(planes[a] && planes[b] && !(planes[a] & planes[b]))) b++;
            if (b >= c.vertices.size()) continue;
            std::vector<uint8_t> run = c.vertices[a].bytes;
            run.insert(run.end(), c.vertices[b].bytes.begin(), c.vertices[b].bytes.end());
            gpu::view_cull::Found found;
            Check(!gpu::view_cull::AllOutside(map, element, run.data() + at, 2, c.endian, found) && found.scanned == 2 &&
                  found.witnessCount == 2 && found.witnesses[0] == 0 && found.witnesses[1] == 1, c.name,
                  "a run across the view is not kept by its two vertices");
            across++;
            break;
        }
        uint32_t scanned = 1;
        Check(!gpu::view_cull::AllOutside(map, element, c.vertices[0].bytes.data() + at, 0, c.endian, scanned) && !scanned,
              c.name, "no vertices at all are left out");
    }

    // One position code in two programs: the same key, the same rows.
    {
        const Made* pair[2] = {};
        for (const Made& m : made)
        {
            if (m.name == "pair0") pair[0] = &m;
            if (m.name == "pair1") pair[1] = &m;
        }
        Check(pair[0] && pair[1] && pair[0]->key.slice == pair[1]->key.slice && pair[0]->key.count == pair[1]->key.count &&
              std::memcmp(pair[0]->key.words, pair[1]->key.words, pair[0]->key.count * 4) == 0, "the pair",
              "one position code in two programs has two keys");
        Check(pair[0] && pair[1] && std::memcmp(&pair[0]->map, &pair[1]->map, sizeof pair[0]->map) == 0, "the pair",
              "one position code in two programs has two sets of rows");
        bool apart = true;
        for (const Made& m : made)
            if (pair[0] && &m != pair[0] && &m != pair[1]) apart = apart && m.key.slice != pair[0]->key.slice;
        Check(apart, "the pair", "another program's position code has the pair's number");
    }

    // The margin: with rows that hand the element through (x, y and w its
    // three floats) and a bound of a half, two vertices beyond a plane by 0.6
    // are left out, and the same two with one beyond it by only 0.4 are kept;
    // the box from 0.6 to 7 beyond a plane is beyond it, the box from 0.4 not.
    {
        gpu::view_cull::Element element;
        element.slot = 95; element.stride = 3; element.offset = 0; element.format = 57;
        element.isSigned = element.isInteger = true;
        element.count = 3; element.dwords = 3;
        gpu::view_cull::Map map{};
        map.x[0] = map.y[1] = map.w[2] = 1.0f;
        map.bound[3] = 0.5f;
        // Each plane's vertex at distance d beyond it: x, y, w.
        const auto beyond = [](int plane, float d, float out[3]) {
            out[0] = plane == 0 ? -1.0f - d : plane == 1 ? 1.0f + d : 0.0f;
            out[1] = plane == 2 ? -1.0f - d : plane == 3 ? 1.0f + d : 0.0f;
            out[2] = plane == 4 ? -d : 1.0f;
        };
        bool outs = true, keeps = true, boxOuts = true, boxKeeps = true;
        for (int plane = 0; plane < 5; plane++)
        {
            float run[3][3];
            beyond(plane, 0.6f, run[0]);
            beyond(plane, 7.0f, run[1]);
            beyond(plane, 0.6f, run[2]);
            uint32_t scanned = 0;
            outs = outs && gpu::view_cull::AllOutside(map, element, reinterpret_cast<const uint8_t*>(run), 3, 0, scanned) &&
                   scanned == 3;
            beyond(plane, 0.4f, run[2]);
            keeps = keeps && !gpu::view_cull::AllOutside(map, element, reinterpret_cast<const uint8_t*>(run), 3, 0, scanned);
            // (Not `far` and `near`: a Windows header may have them as words of its own.)
            gpu::view_cull::Box beyondBox{}, closeBox{};
            for (uint32_t i = 0; i < 3; i++)
            {
                beyondBox.low[i] = std::fmin(run[0][i], run[1][i]);
                beyondBox.high[i] = std::fmax(run[0][i], run[1][i]);
                closeBox.low[i] = std::fmin(run[2][i], run[1][i]);
                closeBox.high[i] = std::fmax(run[2][i], run[1][i]);
            }
            boxOuts = boxOuts && ((gpu::view_cull::BoxBeyond(map, 3, beyondBox) >> plane) & 1) != 0;
            boxKeeps = boxKeeps && ((gpu::view_cull::BoxBeyond(map, 3, closeBox) >> plane) & 1) == 0;
        }
        Check(outs, "the margin", "vertices beyond a plane by more than the bound are not left out");
        Check(keeps, "the margin", "a vertex beyond a plane by less than the bound is left out");
        Check(boxOuts, "the margin", "a box beyond a plane by more than the bound is not said to be");
        Check(boxKeeps, "the margin", "a box that comes within the bound of a plane is said to be beyond it");
    }

    // The window a draw's indices name: lists of every length up to 70 and
    // one of 3,000, 16 and 32 bits wide, against a plain reading of them; and
    // a list with the restart index in it, at each place, is refused.
    {
        uint32_t state = 20261205u;
        const auto next = [&] { state = state * 1664525u + 1013904223u; return state >> 8; };
        bool same = true, refuses = true;
        for (int wide = 0; wide < 2; wide++)
            for (uint32_t count = 0; count <= 71; count++)
            {
                const uint32_t length = count == 71 ? 3000 : count, bytes = wide ? 4 : 2;
                std::vector<uint8_t> list(size_t(length) * bytes + 1);
                uint32_t low = 0xFFFFFFFFu, high = 0;
                const uint32_t top = wide ? 0x00FFFFFFu : 0xFFFEu, base = next() % 40000;
                for (uint32_t i = 0; i < length; i++)
                {
                    const uint32_t value = (base + next() % 20000) % (top + 1);
                    low = value < low ? value : low;
                    high = value > high ? value : high;
                    for (uint32_t b = 0; b < bytes; b++) list[size_t(i) * bytes + b] = uint8_t(value >> (8 * (bytes - 1 - b)));
                }
                uint32_t lowest = 0, highest = 0;
                // From an odd address, as a guest's list may lie.
                std::vector<uint8_t> odd(list.size() + 1);
                std::memcpy(odd.data() + 1, list.data(), list.size());
                const bool got = gpu::view_cull::IndexWindow(odd.data() + 1, length, wide != 0, lowest, highest);
                same = same && got == (length != 0) && (!length || (lowest == low && highest == high));
                for (uint32_t place = 0; place < length; place += length > 100 ? 37 : 1)
                {
                    std::vector<uint8_t> with = list;
                    for (uint32_t b = 0; b < bytes; b++) with[size_t(place) * bytes + b] = 0xFF;
                    refuses = refuses && !gpu::view_cull::IndexWindow(with.data(), length, wide != 0, lowest, highest);
                }
            }
        Check(same, "the indices", "another window than the lowest and the highest index named");
        Check(refuses, "the indices", "a list with the restart index in it is given a window");
    }

    // The file holds what it is said to.
    Check(usable >= 19 && refused >= 12 && rows >= 19 && out >= 30 && kept >= 10 && across >= 10 && boxes >= 200,
          "the vectors", "fewer programs, runs left out or runs kept than the file is made with");
    std::printf("view-cull-test: %d programs taken and %d refused; rows of %d checked at every vertex; %d runs left out,"
                " %d kept, %d across the view; %d vertices beyond a plane by their own box; %d checks, %d failed\n",
                usable, refused, rows, out, kept, across, boxes, g_checks, g_failed);
    return g_failed ? 1 : 0;
}
