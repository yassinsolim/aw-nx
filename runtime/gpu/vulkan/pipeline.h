#pragma once
#include <cstdint>
#include <cstddef>
#include <mutex>
#include <string>

// The Vulkan device the runtime draws on, the pipeline layout every translated
// shader is built against, and the pipeline cache. The translator emits a fixed
// interface (bindings.h), so one layout serves every shader and no reflection
// is needed at bind time. Pipeline *state* is absent: it is decided by the
// register file and the render target, in the renderer.
namespace vk::pipeline
{
    // Brings up a headless device of its own when `device` is null, which is what
    // the offline tools use to put a translated shader in front of a real driver.
    // A borrowed device comes with its instance, which RenderDoc needs to name
    // the device a capture is of; it stays the lender's to destroy.
    bool Initialise(void* device = nullptr, void* physical = nullptr,
                    void* queue = nullptr, uint32_t queueFamily = 0,
                    void* instance = nullptr);
    void Shutdown();
    bool Ready();

    // Creates the device the runtime draws on, with the features and extensions
    // the renderer depends on, plus the caller's own (the swapchain, for the
    // window). Both the presenter's device and the headless one come from here.
    // Opaque handles: a VkPhysicalDevice in, a VkDevice and its VkQueue out.
    // `features` is a pNext chain of feature structures the caller's
    // extensions need, or null.
    bool CreateDevice(void* physical, uint32_t queueFamily,
                      const char* const* extraExtensions, uint32_t extraCount,
                      void** device, void** queue, void* features = nullptr);
    // Whether the physical device (a VkPhysicalDevice) offers a device extension.
    bool DeviceHasExtension(void* physical, const char* name);
    // Its first queue family that can draw; UINT32_MAX if none.
    uint32_t GraphicsFamily(void* physical);

    // The file the pipeline cache is read from at Initialise and written back
    // to at Shutdown (MW2_PIPELINE_CACHE overrides it). The launcher fills it
    // with every shader of the game (launcher/precompile.cpp).
    void SetCachePath(const char* path);
    // Whether Initialise found a cache there the driver took.
    bool CacheLoaded();
    // Whether this run's cache is written back to that file for the next
    // (pipeline_cache_rules.h: not under a Mali driver older than r38).
    bool CacheKept();
    // Pipelines made this run: found in the cache, and compiled by the driver
    // (for the heartbeat).
    void PipelinesMade(uint64_t& found, uint64_t& compiled);

    // A device's VkPhysicalDeviceIDProperties::deviceUUID, in hex: which of
    // the machine's devices it is. `physical` is a VkPhysicalDevice.
    std::string DeviceId(void* physical);
    // The device a headless Initialise brings up from `instance` (a
    // VkInstance): the one `id` names, or with none, the one the game's window
    // would draw on. Its graphics queue family in `family`; null if none.
    void* ChooseDevice(void* instance, const std::string& id, uint32_t* family);
    // The device the next headless Initialise brings up, by DeviceId; empty
    // for ChooseDevice's own choice.
    void SetDevice(const std::string& id);
    // Whether a pipeline's creation can say if it came out of the cache
    // (VK_EXT_pipeline_creation_feedback).
    bool CreationFeedback();
    // Whether MW2_SHADER_STATS=1 is set and the device took
    // VK_KHR_pipeline_executable_properties: pipelines are then created with
    // VK_PIPELINE_CREATE_CAPTURE_STATISTICS_BIT_KHR and handed to LogShaderStats.
    bool ShaderStats();
    // The capture bits a pipeline is created with for LogShaderStats: the
    // statistics, and under MW2_SHADER_IR the internal representations too.
    uint32_t CaptureFlags();
    // Logs the driver's statistics for each executable of a pipeline (a
    // VkPipeline) made with the capture bit, one "shaderstats:" line per stage,
    // tagged with the vertex and pixel shader hashes it was built from and
    // the forms of their modules. With MW2_SHADER_IR=log what the driver
    // compiled each executable to goes into the log as well, a "shaderir:"
    // line each line of it.
    void LogShaderStats(void* pipeline, uint64_t vertexHash, uint64_t pixelHash, uint32_t forms = 0);
    // MW2_SHADER_IR_FOR=<hex>[,<hex>...], with MW2_SHADER_STATS: whether the
    // shader of that microcode hash is one of those named, whose own
    // libraries are compiled with the capture bits and logged -- a pipeline
    // linked from libraries has the libraries' executables, compiled without.
    bool CaptureShader(uint64_t hash);
    // The capture bits of a whole or linked pipeline with that vertex shader:
    // CaptureFlags when no shaders are named, or it is one of them.
    uint32_t CaptureFlagsFor(uint64_t vertexHash);

    const char* DeviceName();
    // The driver's name ("turnip Mesa driver") and what it says of its
    // version ("Mesa 25.3.0"; the version's number where it says nothing),
    // for a performance report (docs/perf-reports.md); empty before the device.
    std::string DriverName();
    std::string DriverVersion();
    // Opaque, so this header stays free of the Vulkan headers: a VkInstance,
    // VkDevice, VkPhysicalDevice and VkQueue, and the queue's family index.
    void*    Instance();
    void*    Device();
    void*    PhysicalDevice();
    void*    Queue();
    uint32_t QueueFamily();
    // Whether an occlusion query may be asked for an exact sample count rather
    // than only "some passed".
    bool     PreciseOcclusionQueries();
    // Whether the device was made with pipeline statistics queries
    // (MW2_TIME_STATS).
    bool     PipelineStatistics();
    // The most a sampler may filter anisotropically; 1 when the device cannot.
    float    MaxAnisotropy();
    // Whether a sampler may filter a cube's faces apart, as Direct3D 9 does.
    bool     NonSeamlessCubes();
    // The most draws one vkCmdDrawMulti*EXT call may make; 0 without
    // VK_EXT_multi_draw.
    uint32_t MultiDraw();
    // The most samplers the texture cache may make: the set's slots or the
    // device's allocation limit, whichever is lower.
    uint32_t Samplers();
    // Whether shaders can be compiled on their own as pipeline libraries and
    // linked quickly (VK_EXT_graphics_pipeline_library with fast linking).
    bool     PipelineLibraries();
    // Whether the device supports dynamic rendering (VK_KHR_dynamic_rendering or core 1.3).
    bool     HasDynamicRendering();
    // Whether the device supports extended dynamic state (VK_EXT_extended_dynamic_state or core 1.3).
    bool     HasExtendedDynamicState();
    // Whether the device runs under the legacy Vulkan 1.1 fallback path (traditional VkRenderPass/VkFramebuffer).
    bool     LegacyMode();
    // Whether the device supports BC texture compression (BC1..BC5).
    bool     TextureCompressionBC();
    // Whether a pixel shader takes one draw record for its whole subgroup
    // (shader::PixelRecord): where the device has subgroup ballot in the
    // fragment stage and is not a Mali, or as MW2_PIXEL_RECORDS says. Without
    // it each pixel reads its own.
    bool     SubgroupPixelRecords();
    // Whether pixel shaders take their float constants as a uniform block the
    // renderer binds at each draw's own (shader::PixelConstants::Uniform, and
    // set 2's third binding): by default where there are no subgroup pixel
    // records and on any Adreno, Mali or NVIDIA, and as MW2_PIXEL_UNIFORMS
    // says.
    bool     UniformPixelConstants();
    // Whether vertex shaders take their float constants as a uniform block,
    // a window of the arena (shader::VertexConstants::Uniform, set 2's
    // bindings::kVertexConstants, its dynamic offset after the pixel
    // constants'): where pixel shaders do, under NVK by default, and as
    // MW2_VERTEX_UNIFORMS says.
    bool     UniformVertexConstants();
    // Whether vertex shaders take vertex data in host byte order, as the
    // renderer then copies it (shader::VertexOrder::Host): everywhere but
    // with a shadow of guest memory, which holds the guest's bytes and is
    // read where it lies. The renderer says which it has each time it makes
    // its arena (ArenaHasShadow), before any shader is built, so a shader
    // and the copies it reads are always of one mind.
    // MW2_HOST_ORDER=0 keeps the exchange in the shaders.
    bool     HostOrderVertices();
    void     ArenaHasShadow(bool has);
    // Whether vertex shaders read the arena through texel buffer views too
    // (shader::VertexArena::Texels, set 2's last two bindings, draw table
    // entries of bindings::kTableTexelWords): by default on an Adreno under
    // Turnip, whose 6xx loads a storage buffer a dword at a time and whose
    // 7xx is faster with them too, and under NVK (the Switch), and as
    // MW2_VERTEX_TEXELS says where the device has such views.
    bool     VertexTexels();
    // Whether pixel shaders read their draw's record and what they sample a
    // slot with as texels of the same views (shader::PixelArena::Texels; a
    // record then holds bindings::kRecordPixelTexels): by default on an
    // Adreno under Turnip and under NVK, and as MW2_PIXEL_TEXELS says where
    // the device has such views.
    bool     PixelTexels();
    // Whether those texels hold the hardware's own texture handles
    // (shader::PixelArena::Handles): with this repository's build of NVK, the
    // console's driver, unless MW2_TEXTURE_HANDLES=0.
    bool     HardwareHandles();
    // Such a handle of a VkImageView and a VkSampler: each one's place in the
    // driver's own tables, the view's in the low bits and the sampler's above
    // them, which are nought without one.
    uint32_t TextureHandle(void* view, void* sampler);
    // Whether a sampler may be made with the mirror-once address mode
    // (VK_KHR_sampler_mirror_clamp_to_edge).
    bool     MirrorClampToEdge();

    // One thing the device did not have and what is done in its place, for
    // the line LogDeviceSummary writes: CreateDevice notes its own, and the
    // renderer the ones it decides (the depth format, the arena's shadow).
    void     NoteFallback(const char* what);
    // "device: <whose chip, which driver, which Vulkan>; fallbacks: ...": the
    // one line of the log that says what kind of device this is and what it
    // is doing without (docs/TESTING-MALI.md).
    void     LogDeviceSummary();
    // The same without "device: ", for the performance report a player
    // shares (adaptive.h); "no device" before there is one.
    std::string DeviceSummary();
    // What CreateDevice refused the device for ("descriptor indexing"), for
    // the message the app shows instead of a black screen; "" when it did
    // not refuse it.
    const char* Refusal();

    // The device has one queue, and the window thread and the GPU thread both
    // submit to it; Vulkan requires a queue to be externally synchronised.
    std::mutex& QueueMutex();

    // A VkResult that is not VK_SUCCESS. VK_ERROR_DEVICE_LOST also ends the run,
    // once, saying so: after the driver resets the GPU nothing submitted again
    // will finish, and a window left waiting on it stops answering its close
    // button. `where` names what was being waited for or submitted.
    bool Failed(int vkResult, const char* where);
    // What ending the run means is the runtime's business, not this file's --
    // the offline tools link it too. Without a handler a lost device is only
    // reported.
    void OnDeviceLost(void (*handler)(const char* why));

    // Opaque: VkDescriptorSetLayout, VkPipelineLayout.
    void* SetLayout(uint32_t set);
    void* Layout();

    // Creates one graphics pipeline through the pipeline cache: `createInfo`
    // is a VkGraphicsPipelineCreateInfo, `pipeline` a VkPipeline to fill, and
    // the answer a VkResult. The cache is several of the driver's, one still
    // added to and the ones closed before it (pipeline.cpp), so a creation is
    // first asked of each without compiling
    // (VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) and compiled
    // only when none holds it. `fromCache`: 1 one of them held it, 0 the
    // driver compiled it, -1 not asked -- the device cannot be, there is no
    // cache, or the creation compiles nothing (a library of state alone, a
    // fast link). Any thread; on the phones one creation at a time, with the
    // cache to itself.
    int CreateGraphicsPipeline(const void* createInfo, void* pipeline, int* fromCache = nullptr);
    void SaveCache();
    // Whether a level is loading or its world is drawn (a run of world
    // frames, the last of them within half a second), and not a menu, a
    // film or the room Advanced Warfare's multiplayer menus are drawn over
    // (vk::renderer::LobbyLoading): the Switch's cache is written in those,
    // and in a level only when 48 MB of it are unwritten
    // (pipeline_cache_rules.h, PlayWrite). Any thread
    // (renderer_libraries.cpp).
    bool InALevel();
#ifdef MW2_SWITCH
    // The HOME menu's close: the system asked the game to end `msAgo` ms
    // ago. From here on the cache's write is held to the part of the
    // system's 15 s that is its own (pipeline_cache_rules.h), the one under
    // way on the saver's thread as much as the close's: one that is begun is
    // given up, its file as it was, when that time is gone.
    void CloseAsked(uint32_t msAgo);
    // The cache as the run leaves it at that close: written whatever
    // SaveCache's waits say (it is still only written when it holds more
    // than its file), with the index and the log's line, as Shutdown writes
    // it before it destroys. `makeRoom` is called when the heap has no piece
    // as large as the cache for its copy, which a long session no longer
    // has, and the copy asked for once more. The log says what came of it
    // either way.
    void SaveCacheAtEnd(void (*makeRoom)());
#endif
    // Whether the driver is given one creation at a time (a phone's, unless
    // it is Turnip): threads compiling side by side then only wait in turn.
    bool OneCreation();

    // Creates and destroys a shader module: a stronger check than spirv-val,
    // because it is the compiler that will actually run the shader.
    bool CreateModule(const uint32_t* spirv, size_t words, const char** error);
}
