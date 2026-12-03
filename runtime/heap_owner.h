#pragma once
// Whose allocation this is, for the Switch's heap census (MW2_HEAP_CENSUS,
// switch/heap_switch.cpp): the calling thread's allocations carry the owner
// named by the innermost Owned on its stack. Nothing anywhere else.
#include <cstdint>

namespace heap
{
    enum Owner : uint8_t
    {
        kOther,
        kShaders,        // a shader translated and compiled: the driver's NIR, its code, the library
        kPipelines,      // a pipeline linked from libraries, fast or optimised
        kPipelineCache,  // the driver's cache read at the start and copied to be saved
        kTextures,       // a texture read, its image, its view, the staging
        kTextureMemory,  // the device memory textures are carved from
        kRenderer,       // the frame arena, targets, command buffers, descriptors
        kPresenter,
        kTitle,          // the title's own threads: files read, the kernel's objects
        kAudio,
        kThreads,        // a thread's stack
        kOwners
    };

    inline const char* Name(uint8_t owner)
    {
        static const char* const names[kOwners] = { "other", "shaders", "pipelines", "pipeline cache", "textures",
                                                    "texture memory", "renderer", "presenter", "title", "audio",
                                                    "thread stacks" };
        return owner < kOwners ? names[owner] : "?";
    }

#if defined(MW2_SWITCH) && !defined(MW2_SWITCH2)
    // The calling thread's owner from here on; what it was comes back.
    uint8_t SetOwner(uint8_t owner);
#else
    inline uint8_t SetOwner(uint8_t) { return kOther; }
#endif

    struct Owned
    {
        explicit Owned(Owner owner) : m_was(SetOwner(owner)) {}
        ~Owned() { SetOwner(m_was); }
        Owned(const Owned&) = delete;
        Owned& operator=(const Owned&) = delete;

    private:
        uint8_t m_was;
    };
}
