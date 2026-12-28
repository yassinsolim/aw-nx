#pragma once
// MW2_JOB_NAP (job_nap.cpp): the engine's job worker asleep where it would
// scan a closed job type over and over.

namespace job_nap
{
    // MW2_PLAY_TURN's `nonap` arm: the worker spins as the console's does for
    // as long as the turn lasts.
    void Set(bool on);
}
