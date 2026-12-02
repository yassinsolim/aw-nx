#pragma once
#include <cstdint>

// The GPU, from the kernel's and D3D9's side.
//
// MW2's D3D9 is statically linked, so it is already recompiled and running: it
// builds real PM4 command streams and publishes a ring write pointer. A thread
// here consumes that stream as the console's command processor does, and the
// draws in it are rendered with Vulkan (vulkan/renderer.h).
namespace gpu
{
    void Initialise();
    void Shutdown();
#ifdef MW2_SWITCH
    // The Switch's close from the HOME menu (crash::RequestClose): the threads
    // that draw are stopped, the run's last lines are logged and the shader
    // list and the pipeline cache are written, and nothing is destroyed. The
    // system takes the device, its memory and the GPU's channel back with
    // the process, and has it ended 15 seconds after it asked,
    // `closeAskedMsAgo` ms ago. What each step took, in milliseconds, for
    // the log's line.
    struct CloseTimes
    {
        uint32_t consumer = 0, presenter = 0, renderer = 0, shaderList = 0, pipelineCache = 0;
    };
    CloseTimes StopForClose(uint32_t closeAskedMsAgo);
#endif

    // The Vd* kernel imports funnel here.
    void SetRingBuffer(uint32_t basePhysical, uint32_t sizeLog2);
    void SetReadPointerWriteBack(uint32_t addressPhysical, uint32_t blockSizeLog2);
    void SetInterruptCallback(uint32_t callback, uint32_t context);
    // VdSwap: one frame submitted.
    void Swap();
    // Frames the title has submitted (VdSwap calls).
    uint64_t FrameCount();

    // True while a command processor is consuming the ring, so work that must
    // happen at a point in the stream can be left to it.
    bool Consuming();

    // After each of the title's presents.
    void Presented();

    // The block D3D9 polls for the command processor's progress through its
    // command-buffer arena: a position at +4 and a sequence counter at +0.
    void SetArenaProgressBlock(uint32_t address);
    uint32_t GetArenaProgressBlock();
    uint32_t GetArenaSequence();
    // D3D9's wait for arena space, asleep: returns once the block at guest
    // address `block` reports the position and sequence D3D asked for, or
    // after 20 ms without. The title's own wait spins, which
    // was a third of a core of its render thread whenever the command
    // processor was the slower of the two (AYN Thor, Survival).
    void AwaitArenaProgress(uint32_t block, uint32_t position, uint32_t sequence);
    // D3D9's poll between the checks of its waits on the GPU, asleep:
    // returns once the sequence at the block's +0 differs from `seen`, or
    // after `longestUs` for the waits on some other word.
    void AwaitProgressChange(uint32_t block, uint32_t seen, uint32_t longestUs);
#if defined(MW2_ANDROID) && !defined(MW3_TITLE)
    void ForceArenaProgress(uint32_t sequence, uint32_t position);
#endif
    bool CheckArenaWaitDeadlock(uint64_t maxWaitUs, uint32_t& outSeq, uint32_t& outPos);

    // The display's 256-entry colour table, as the scanout hardware holds it:
    // ten bits per channel, blue in the low bits. False until the title has
    // filled it. Read from the presenting thread, written by the ring consumer.
    bool DisplayColourTable(uint32_t out[256]);

    void Report();
}
