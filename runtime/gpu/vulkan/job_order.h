// The order the shader workers and the pipeline optimiser take their jobs in
// (renderer_libraries.cpp), apart so it can be checked without a device
// (tests/job_order_test.cpp).
//
// Both queues hold what a draw is drawn with and, under MW2_LEAN_VS, what
// only makes a draw cheaper: a vertex shader's form (shader::form) and the
// pipeline it is drawn with. A draw whose shader is not built is skipped,
// and a pipeline that is only fast-linked draws with that link until its
// optimised one is in. On the console such a draw writes no colour: NVK
// compiles a fragment shader library without the colour attachments, which
// switch/patches/mesa-mw2nx.patch's dead-colour pass takes for none, so it
// takes every colour write out (the driver's source, and its statistics: a
// fast link's pixel shader a median 42 instructions, the optimised one's
// 549). A form's job is never what a draw waits for: the draw keeps the
// module that fits everything meanwhile.
//
// The forms went first in both queues: the workers took the newest shader a
// draw asked for, a form included, and the optimiser took its jobs in turn,
// a few hundred forms among them as a level began. In Induction's drop pod
// (8 Dec 2026, NxGhostHome's gh_d1 against gh_b1) about 130 of the title's
// pipelines were still fast-linked 20 s after the same launch without the
// forms had optimised them, over the whole of the crew's close-up, which
// came out dark and untextured. A form now waits for every job a draw is
// waiting for, and the close-up is drawn as without forms (lf_a1).
//
// The optimiser also runs only on the CPU time nothing else wants
// (platform::IdleThreadPriority), and the workers compiling forms in play
// took that time: in Atlas (lf_t1 against lf_t0, 8 Dec 2026) the fast links
// were drawn 842 ms on average and 17.3 s at the most, against 389 ms and
// 4.1 s without forms, their optimised links about 10 s later. So a worker
// takes a form only while no fast link waits for its optimised link (Next),
// and the optimiser stops giving way once the links are late (TakesItsShare).
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <utility>

namespace vk::renderer::order
{
    // A job's rank: a lower one is taken first.
    enum class Rank : uint8_t
    {
        Drawn = 0,      // a draw waits for it, or draws with a fast link meanwhile
        Form = 1,       // MW2_LEAN_VS: only makes a draw that has its own cheaper
        Prepared = 2,   // compiled ahead of any draw, as the title loads
    };

    // Puts `job` into `queue`, which is kept in rank order. `newestFirst`:
    // ahead of the jobs of its own rank (the shader a draw asked for last is
    // the one it is waiting for now); otherwise behind them, in turn. The
    // place is found by halving, as the warm-up queues thousands of links.
    template <class Queue, class RankOf>
    void Enqueue(Queue& queue, typename Queue::value_type job, RankOf rankOf, bool newestFirst)
    {
        const Rank rank = rankOf(job);
        const auto at = std::partition_point(queue.begin(), queue.end(), [&](const auto& queued) {
            return newestFirst ? rankOf(queued) < rank : rankOf(queued) <= rank;
        });
        queue.insert(at, std::move(job));
    }

    // The job a shader worker takes now, or `queue.end()`: the first in rank
    // order, but in play none of the load's (only what a draw waits for), and
    // a form only while no fast link waits for its optimised link
    // (`fastLinks`); forms held so are passed over for the load's shaders
    // outside play.
    template <class Queue, class RankOf>
    typename Queue::iterator Next(Queue& queue, RankOf rankOf, bool playing, uint32_t fastLinks)
    {
        for (auto job = queue.begin(); job != queue.end(); ++job)
        {
            const Rank rank = rankOf(*job);
            if (rank == Rank::Form && fastLinks) continue;
            if (rank == Rank::Prepared && playing) break;
            return job;
        }
        return queue.end();
    }

    // Whether the optimiser is to take its share of the cores with the title's
    // threads for a job a draw has waited `waited` for, instead of only what
    // they leave. `colourless`: a fast link writes no colour here (above).
    // With a full pipeline cache a link takes a few hundred milliseconds and
    // this never comes about. The first launch after the shaders or the driver
    // changed makes them all: Terrace's map was drawn for minutes with walls
    // and ground missing, 119 s a fast link on average, as the optimiser got
    // about half a core (n27a, 29 Dec 2026).
    inline bool TakesItsShare(Rank rank, std::chrono::steady_clock::duration waited, bool colourless)
    {
        return colourless && rank == Rank::Drawn && waited > std::chrono::seconds(1);
    }

    // The form to link next, or `forms.end()`: of those not handed to the
    // optimiser yet, the one the most indices were drawn without. In the order
    // they were first drawn, a level's most costly programs can wait behind
    // hundreds of forms that hardly draw.
    template <class Forms>
    typename Forms::iterator Heaviest(Forms& forms)
    {
        auto heaviest = forms.end();
        for (auto form = forms.begin(); form != forms.end(); ++form)
            if (!form->second.handed && (heaviest == forms.end() || form->second.indices > heaviest->second.indices))
                heaviest = form;
        return heaviest;
    }
}
