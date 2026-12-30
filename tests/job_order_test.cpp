// The order the shader workers and the pipeline optimiser take their jobs in
// (runtime/gpu/vulkan/job_order.h), checked on a PC.
//
//   * The workers' queue: the shader a draw asked for last ahead of all, then
//     the other shaders draws wait for, newest first; a vertex shader's form
//     (MW2_LEAN_VS) behind every one of those and ahead of the shaders the
//     load handed over, the forms in the order they were asked for; a loaded
//     shader a draw then asks for goes to the front.
//   * The optimiser's queue: a fast link's optimised link ahead of every
//     form's pipeline, each kind in the order asked for; of the forms the
//     consumer holds back, the one most is drawn without next (Heaviest).
//   * What a worker takes (Next): in play nothing of the load's; a form only
//     while no fast link waits for its optimised link, the forms held passed
//     over for the load's shaders outside play.
//   * The drop pod as the console's log has it (NxGhostHome's gh_d1 against
//     gh_b1, 8 Dec 2026): a few hundred forms' pipelines asked for as the
//     level began, then about 130 of the title's pipelines fast-linked over
//     the next seconds, with one optimiser thread taking a link at a time. Each
//     fast link is drawn with until its optimised link is in -- on the console
//     without colour. Before, in the order asked for, they waited behind every
//     form already asked for; now a fast link waits for the fast links before
//     it and at most the one link the optimiser is making, however many forms
//     there are.
#include "gpu/vulkan/job_order.h"
#include <algorithm>
#include <cstdio>
#include <deque>
#include <map>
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
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    using vk::renderer::order::Enqueue;
    using vk::renderer::order::Next;
    using vk::renderer::order::Rank;

    struct Job
    {
        std::string name;
        Rank rank;
    };

    const auto kRankOf = [](const Job& job) { return job.rank; };

    std::string Names(const std::deque<Job>& queue)
    {
        std::string names;
        for (const Job& job : queue) names += (names.empty() ? "" : " ") + job.name;
        return names;
    }

    // The workers' queue (renderer_libraries.cpp): what a draw asks for
    // newest first, a form in turn behind those, the load's at the back.
    void Workers()
    {
        std::deque<Job> queue;
        Enqueue(queue, { "A", Rank::Prepared }, kRankOf, false);
        Check(Names(queue) == "A", "a loaded shader into an empty queue: " + Names(queue));
        Enqueue(queue, { "B", Rank::Prepared }, kRankOf, false);
        Check(Names(queue) == "A B", "the load's shaders in the order handed over: " + Names(queue));
        Enqueue(queue, { "X", Rank::Drawn }, kRankOf, true);
        Check(Names(queue) == "X A B", "a draw's shader ahead of the load's: " + Names(queue));
        Enqueue(queue, { "F1", Rank::Form }, kRankOf, false);
        Check(Names(queue) == "X F1 A B", "a form behind the draw's shader, ahead of the load's: " + Names(queue));
        Enqueue(queue, { "Y", Rank::Drawn }, kRankOf, true);
        Check(Names(queue) == "Y X F1 A B", "the newest draw's shader first: " + Names(queue));
        Enqueue(queue, { "F2", Rank::Form }, kRankOf, false);
        Check(Names(queue) == "Y X F1 F2 A B", "the forms in the order asked for: " + Names(queue));
        Enqueue(queue, { "F3", Rank::Form }, kRankOf, false);
        Enqueue(queue, { "Z", Rank::Drawn }, kRankOf, true);
        Check(Names(queue) == "Z Y X F1 F2 F3 A B",
              "a draw's shader asked for after the forms still goes ahead of them: " + Names(queue));
        // A loaded shader a draw asks for (DemandShader moves it).
        Job b = queue.back();
        queue.pop_back();
        b.rank = Rank::Drawn;
        Enqueue(queue, b, kRankOf, true);
        Check(Names(queue) == "B Z Y X F1 F2 F3 A", "a loaded shader a draw asks for goes first: " + Names(queue));
        // In play the workers take only what draws asked for: everything ahead
        // of the first loaded shader, every draw's before any form.
        size_t firstForm = queue.size(), lastDrawn = 0;
        for (size_t i = 0; i < queue.size(); i++)
        {
            if (queue[i].rank == Rank::Form && firstForm == queue.size()) firstForm = i;
            if (queue[i].rank == Rank::Drawn) lastDrawn = i;
        }
        Check(lastDrawn < firstForm, "no form ahead of a shader a draw waits for");
        Check(queue.back().rank == Rank::Prepared, "the load's shaders last");
    }

    // The optimiser's queue: a fast link's optimised link ahead of the forms'.
    void Optimiser()
    {
        std::deque<Job> queue;
        Enqueue(queue, { "G1", Rank::Form }, kRankOf, false);
        Enqueue(queue, { "L1", Rank::Drawn }, kRankOf, false);
        Enqueue(queue, { "G2", Rank::Form }, kRankOf, false);
        Enqueue(queue, { "L2", Rank::Drawn }, kRankOf, false);
        Enqueue(queue, { "L3", Rank::Drawn }, kRankOf, false);
        Enqueue(queue, { "G3", Rank::Form }, kRankOf, false);
        Check(Names(queue) == "L1 L2 L3 G1 G2 G3",
              "fast links in the order asked for, then the forms in theirs: " + Names(queue));
    }

    // What a worker takes from its queue, in play or not, with fast links
    // waiting for their optimised links or none.
    void Taking()
    {
        std::deque<Job> queue;
        const auto next = [&](bool playing, uint32_t fastLinks) {
            const auto at = Next(queue, kRankOf, playing, fastLinks);
            return at == queue.end() ? std::string("none") : at->name;
        };
        Enqueue(queue, { "A", Rank::Prepared }, kRankOf, false);
        Enqueue(queue, { "F", Rank::Form }, kRankOf, false);
        Enqueue(queue, { "X", Rank::Drawn }, kRankOf, true);
        Check(next(true, 5) == "X" && next(false, 5) == "X", "a draw's shader first, fast links waiting or not");
        queue.pop_front();
        Check(next(true, 0) == "F", "in play a form once no fast link waits");
        Check(next(true, 5) == "none", "in play no form while fast links wait, and nothing of the load's");
        Check(next(false, 5) == "A", "outside play the load's shader past a form held back");
        Check(next(false, 0) == "F", "outside play the form first once no fast link waits");
        queue.erase(queue.begin());
        Check(next(true, 0) == "none" && next(false, 0) == "A", "the load's shaders only outside play");
        queue.clear();
        Check(next(false, 0) == "none", "an empty queue gives nothing");
    }

    // One optimiser thread, a link of `cost` ms at a time. Forms are asked for
    // at 0 ms, then a fast link every `every` ms; how long each fast link is
    // drawn with until its optimised link is in. `ranked`: as now; otherwise
    // every job at the back, as before.
    struct Waits
    {
        double longest = 0, total = 0;
        size_t links = 0;
    };

    Waits DropPod(size_t forms, size_t links, double cost, double every, bool ranked)
    {
        struct Queued
        {
            Job job;
            double asked;
        };
        std::deque<Queued> queue;
        const auto rankOf = [](const Queued& queued) { return queued.job.rank; };
        auto ask = [&](Job job, double at) {
            if (ranked) Enqueue(queue, Queued{ std::move(job), at }, rankOf, false);
            else queue.push_back(Queued{ std::move(job), at });
        };
        for (size_t i = 0; i < forms; i++) ask({ "form", Rank::Form }, 0.0);
        Waits waits;
        double now = 0;
        size_t asked = 0;
        while (!queue.empty() || asked < links)
        {
            // The fast links asked for by the time the optimiser takes its next.
            while (asked < links && double(asked) * every <= now)
            {
                ask({ "link", Rank::Drawn }, double(asked) * every);
                asked++;
            }
            if (queue.empty())
            {
                now = double(asked) * every;
                continue;
            }
            const Queued next = queue.front();
            queue.pop_front();
            now += cost;
            if (next.job.rank == Rank::Drawn)
            {
                const double waited = now - next.asked;
                waits.longest = std::max(waits.longest, waited);
                waits.total += waited;
                waits.links++;
            }
        }
        return waits;
    }

    void DropPods()
    {
        // As gh_d1: some 300 forms' links asked for, 130 fast links over 6 s,
        // the console's optimised link taken at 150 ms.
        const Waits before = DropPod(300, 130, 150.0, 45.0, false);
        const Waits now = DropPod(300, 130, 150.0, 45.0, true);
        const Waits none = DropPod(0, 130, 150.0, 45.0, true);
        std::printf("drop pod, longest wait of a fast link: %.1f s in the order asked for, %.1f s now, %.1f s"
                    " without forms\n", before.longest / 1000.0, now.longest / 1000.0, none.longest / 1000.0);
        Check(before.links == 130 && now.links == 130, "every fast link optimised");
        Check(before.longest >= 300 * 150.0, "before, a fast link waited behind every form");
        Check(now.longest <= none.longest + 150.0,
              "now, the forms hold a fast link back by one link at the most");
        // However many forms there are, and whether the fast links come faster
        // than the optimiser takes them or slower.
        for (size_t forms : { 1, 10, 100, 1000 })
            for (double every : { 10.0, 500.0 })
            {
                const Waits w = DropPod(forms, 50, 120.0, every, true);
                const Waits n = DropPod(0, 50, 120.0, every, true);
                Check(w.longest <= n.longest + 120.0,
                      "forms " + std::to_string(forms) + ", a fast link every " + std::to_string(int(every)) +
                          " ms: the longest wait is that without forms, plus one link");
            }
    }

    using vk::renderer::order::Heaviest;

    // The forms' links: the one most is drawn without, whichever was asked
    // for first, each once.
    void Heavy()
    {
        struct Form { uint64_t indices; bool handed; };
        std::map<std::string, Form> forms{ { "a", { 30, false } }, { "b", { 900, false } },
                                           { "c", { 0, false } }, { "d", { 5000, true } } };
        std::string taken;
        for (auto form = Heaviest(forms); form != forms.end(); form = Heaviest(forms))
        {
            taken += form->first;
            form->second.handed = true;
            if (form->first == "b") forms["e"] = { 40, false };   // asked for meanwhile
        }
        Check(taken == "beac", "the heaviest form first, those handed over passed by: " + taken);
    }

    // The optimiser gives way to the title until a fast link that writes no
    // colour has been drawn for more than a second, and never for a form.
    void Sharing()
    {
        using namespace std::chrono_literals;
        using vk::renderer::order::TakesItsShare;
        Check(!TakesItsShare(Rank::Drawn, 600ms, true), "a link in time leaves the cores to the title");
        Check(TakesItsShare(Rank::Drawn, 1500ms, true), "a late one takes its share of them");
        Check(!TakesItsShare(Rank::Drawn, 60s, false), "not where a fast link draws its colours");
        Check(!TakesItsShare(Rank::Form, 60s, true), "nor for a form, which nothing waits for");
    }
}

int main()
{
    Workers();
    Optimiser();
    Taking();
    DropPods();
    Heavy();
    Sharing();
    std::printf("job-order: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
