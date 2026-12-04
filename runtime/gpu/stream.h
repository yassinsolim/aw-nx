#pragma once
#include <cstdint>

// A stretch of the command stream kept in a file, with the guest memory it
// reads, and played back without the title.
//
// A run of the title is never the same twice: its frames depend on the
// clock, on its threads and on what has streamed in, so two builds cannot
// be timed on one input by playing it, nor their frames compared bit for
// bit. A recording is the same every time: the ring's batches as the
// consumer took them, and before each batch the pages of guest memory that
// changed since the batch before, so every packet finds the memory it found
// in the recorded run (the title has what a batch reads in place before it
// moves the ring's write pointer past it). A replay starts the runtime as
// ever, loads the same executable, and has the ring consumer execute the
// file where it would have executed the ring.
//
//   MW2_RECORD_STREAM=<file>   records from MW2_RECORD_STREAM_AFTER=<seconds>
//                              into the run (60) for MW2_RECORD_STREAM_FRAMES
//                              swaps (120). The run is slow while it lasts:
//                              all of the bank is compared at every batch.
//   MW2_REPLAY_STREAM=<file>   plays it MW2_REPLAY_PASSES times over (3) and
//                              ends the run: the first pass compiles and
//                              uploads what the others then find there. Each
//                              pass says the consumer's thread's time in the
//                              stream, a draw and a frame. MW2_REPLAY_CPU=<n>
//                              holds the consumer to that processor.
//   MW2_FRAME_HASHES=<file>    (any run) what every finished frame's pixels
//                              sign as: two replays of one file by two builds
//                              that draw the same write the same lines.
//
// Diagnostics builds only. docs/rendering.md, "Timing the ring consumer".
namespace gpu::stream
{
    // The ring consumer's, around every batch it executes: nothing unless a
    // recording was asked for and is not over. `idled`: the ring had stood
    // empty long enough for the consumer to hand its work on.
    void BeforeBatch(uint32_t base, uint32_t readIndex, uint32_t mask, uint32_t dwords, bool idled);
    void AfterBatch();

    // The file to replay, or null.
    const char* ReplayFile();
    // On the ring consumer's thread, in place of its loop over the ring;
    // returns when every pass is done or the run is ending.
    void Replay();
}
