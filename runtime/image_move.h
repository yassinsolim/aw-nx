#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

// MW2's streamed-image pool and the copies it has the GPU make (image_move.cpp).
namespace imagepool
{
    // For the command processor, at every draw while CopiesWaiting(): the draw's
    // c0.x (the memory-export stream constant) and vertex shader. When they name
    // a copy the pool asked for, the copy is made now -- the point in the stream
    // where the console's GPU makes it.
    bool CopiesWaiting();
    void AtDraw(uint32_t streamConstant, uint64_t vertexShader);
    // At each swap packet the parse meets; `parsedFrames` counts them. A copy
    // whose frame the parse has left behind without meeting its draw is made
    // anyway, so the pool's blocks never go uncopied.
    void AtFrameEnd(uint64_t parsedFrames);

    // Every copy in the last `frames` frames with either end on this physical
    // range, oldest first, for the log line of a texture that reached the
    // screen empty.
    void DescribeMovesAround(uint32_t physicalAddress, uint32_t size, uint64_t frames,
                             char* out, size_t bytes);

    // For a recorded command stream (gpu/stream.h). The copies are asked for
    // by the title, which a replay has not got: a recording keeps each one
    // queued while it is on (TakeAsked: those since the last call, in order,
    // with how many frames the title was ahead of the parse's `parsedFrames`
    // when it asked), and a replay queues it again at the same place in the
    // stream (Queue), where its draw then makes it.
    struct AskedCopy
    {
        uint32_t destination, source, size, streamConstant, drawsLeft, striped;
        int32_t framesAhead;
    };
    void Record(bool on);
    void TakeAsked(std::vector<AskedCopy>& out, uint64_t parsedFrames);
    void Queue(const AskedCopy& copy, uint64_t parsedFrames);

    void Report();
}
