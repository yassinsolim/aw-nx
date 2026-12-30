// runtime/priority_sort.h against std::sort with the title's own comparison
// of two images (sub_820FFE90 of update 17): the same order, from lists of
// every length it meets, or nothing touched where that comparison is no order.
#include "priority_sort.h"

#include <cstdio>
#include <random>

namespace
{
    constexpr size_t kImages = 22400;
    int g_failures = 0;
    void Expect(bool held, const char* what, unsigned trial)
    {
        if (held) return;
        std::printf("FAILED (%u): %s\n", trial, what);
        ++g_failures;
    }

    struct List
    {
        std::vector<int32_t> priorities = std::vector<int32_t>(kImages);
        std::vector<uint16_t> ids;

        std::vector<uint8_t> IdsAsKept() const
        {
            std::vector<uint8_t> bytes;
            for (uint16_t id : ids) bytes.push_back(uint8_t(id >> 8)), bytes.push_back(uint8_t(id));
            return bytes;
        }
        std::vector<uint8_t> PrioritiesAsKept() const
        {
            std::vector<uint8_t> bytes;
            for (int32_t p : priorities) for (int shift = 24; shift >= 0; shift -= 8) bytes.push_back(uint8_t(uint32_t(p) >> shift));
            return bytes;
        }
        void SortAsTheTitle()
        {
            std::sort(ids.begin(), ids.end(), [&](uint16_t a, uint16_t b) {
                const int32_t apart = int32_t(uint32_t(priorities[a]) - uint32_t(priorities[b]));
                return apart ? apart < 0 : a < b;
            });
        }
    };

    // `spread`: how many priorities there are to choose from.
    List Made(std::mt19937& random, size_t count, int64_t from, int64_t spread, bool ascending)
    {
        List list;
        for (int32_t& p : list.priorities) p = int32_t(from + int64_t(random() % uint64_t(spread)));
        for (size_t i = 0; i < kImages; i++) list.ids.push_back(uint16_t(i));
        std::shuffle(list.ids.begin(), list.ids.end(), random);
        list.ids.resize(count);
        if (ascending) std::sort(list.ids.begin(), list.ids.end());
        return list;
    }
}

int main()
{
    std::mt19937 random(1);
    unsigned trial = 0;
    for (size_t count : { 0, 1, 2, 3, 40, 255, 256, 257, 2000, 9000, 22400 })
        for (auto [from, spread] : { std::pair<int64_t, int64_t>{ -5, 1 }, { -5, 10 }, { -100000, 200000 }, { INT32_MIN, 1000 },
                 { INT32_MIN, int64_t(1) << 31 }, { 0, int64_t(1) << 31 }, { -(int64_t(1) << 30), int64_t(1) << 31 } })
            for (bool ascending : { false, true })
            {
                List list = Made(random, count, from, spread, ascending);
                std::vector<uint8_t> ids = list.IdsAsKept();
                const std::vector<uint8_t> priorities = list.PrioritiesAsKept();
                Expect(priority_sort::Sort(ids.data(), count, priorities.data()), "it is sorted", ++trial);
                list.SortAsTheTitle();
                Expect(ids == list.IdsAsKept(), "in the title's order", trial);
                Expect(priority_sort::Sort(ids.data(), count, priorities.data()) && ids == list.IdsAsKept(), "a sorted list stays", trial);
            }

    // The least and the greatest further apart than a subtraction holds.
    List far = Made(random, 1000, 0, 1000, false);
    far.priorities[far.ids[3]] = INT32_MIN;
    std::vector<uint8_t> ids = far.IdsAsKept();
    Expect(!priority_sort::Sort(ids.data(), 1000, far.PrioritiesAsKept().data()) && ids == far.IdsAsKept(), "left to the title", 0);

    if (g_failures) return std::printf("%d failures\n", g_failures), 1;
    std::printf("priority_sort_test: ok\n");
}
