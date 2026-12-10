# The checks `ctest` runs: the durable write, the log's repeat counting, the
# software block-compressed decoder and the DemonWare lobby stand-in. They are
# defined in a project of their own
# so they can be configured on a tree that cannot build the runtime -- the root
# CMakeLists refuses to configure without the recompiled guest code, which is
# made from the disc's executables and is in no repository, so a CI runner has
# none of it (.github/workflows/tests.yml). The root includes this same file,
# so a local `ctest` runs exactly what CI runs:
#
#   cmake -S tests -B build-tests -G Ninja
#   ctest --test-dir build-tests --output-on-failure
#
# Nothing here needs a disc, a game file, a GPU or the guest image: each check
# depends on one source file and the headers around it.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.20)
    project(mw2checks CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release)
    endif()
    enable_testing()
endif()

set(MW2_RUNTIME "${CMAKE_CURRENT_SOURCE_DIR}/../runtime")

# bc_decoder.cpp includes <vulkan/vulkan.h> for the format constants it answers
# with. It opens no device and calls into no driver, so the headers are all it
# needs; Windows has none to find and fetches them as the root build does. The
# root build has already done this when it includes this file, hence the test
# for the target rather than for the platform alone.
if(NOT TARGET Vulkan::Vulkan)
    if(WIN32)
        include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/vulkan-windows.cmake")
    else()
        find_package(Vulkan)
    endif()
endif()

# ---- durable writes --------------------------------------------------------
# Unlike the tools in ../tools, which are harnesses to be read, this asserts:
# a save survives losing the process part-way, a replacement leaves the previous
# contents whole, a successful write leaves no `.tmp`, one left by a dead run is
# not mistaken for the target, and sizes round-trip across block boundaries.
add_executable(durable-test
    "${CMAKE_CURRENT_SOURCE_DIR}/durable_test.cpp"
    "${MW2_RUNTIME}/kernel/durable.cpp")
target_include_directories(durable-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME durable COMMAND durable-test)

# ---- achievements ----------------------------------------------------------
# The SPA's reader on an XDBF made in the test and on damaged ones, the XEX
# resource the SPA is found by, the unlock file (once only, on disk before the
# title hears, read back, its backup read when it was lost), names.toml's text
# and the popup's queue and fade (runtime/achievements.h).
add_executable(achievements-test
    "${CMAKE_CURRENT_SOURCE_DIR}/achievements_test.cpp"
    "${MW2_RUNTIME}/xdbf.cpp"
    "${MW2_RUNTIME}/achievement_store.cpp"
    "${MW2_RUNTIME}/toast.cpp"
    "${MW2_RUNTIME}/kernel/durable.cpp")
target_include_directories(achievements-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME achievements COMMAND achievements-test)

# ---- the log's repeat counting ---------------------------------------------
# The rule that keeps a run readable when it logs one thing a thousand times
# (runtime/log.h): a line is written as it doubles with the count beside it, two
# lines differing only by an address are one kind, and a repetition in progress
# cannot flood.
add_executable(log-test
    "${CMAKE_CURRENT_SOURCE_DIR}/log_repeat_test.cpp")
target_include_directories(log-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME log COMMAND log-test)

# ---- the software block-compressed decoder ---------------------------------
# What a GPU without native BC support samples (bc_decoder.cpp), checked against
# a decoder written from the formats themselves -- so a wrong index bit order,
# an endpoint swap or a row stride fails here rather than looking like a bad
# texture on one phone.
add_executable(bc-test
    "${CMAKE_CURRENT_SOURCE_DIR}/bc_decoder_test.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/bc_decoder.cpp")
target_include_directories(bc-test PRIVATE "${MW2_RUNTIME}")
if(TARGET Vulkan::Vulkan)
    target_link_libraries(bc-test PRIVATE Vulkan::Vulkan)
    target_compile_definitions(bc-test PRIVATE MW2_HAVE_VULKAN=1)
endif()
add_test(NAME bc COMMAND bc-test)

# ---- volume textures -------------------------------------------------------
# Where every level of a 3D texture lives in guest memory (runtime/gpu/texture.cpp),
# checked against Xenia's GetGuestTextureLayout transcribed for the comparison:
# the spans, the level offsets, and that untiling a volume reads each level from
# its own place. The depth term of a volume's level stride is what the code
# called unchecked.
add_executable(volume-test
    "${CMAKE_CURRENT_SOURCE_DIR}/texture_volume_test.cpp"
    "${MW2_RUNTIME}/gpu/texture.cpp")
target_include_directories(volume-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME volume COMMAND volume-test)

# ---- the texture cache's image memory --------------------------------------
# Ranges of blocks (runtime/gpu/vulkan/image_memory.cpp) against a driver the
# check makes itself -- the fullest block a range fits in first, a range given
# back while its image lingers and the block kept while that image is bound to
# it, a smaller block and then memory of its own when a whole block cannot be
# had -- which is what a Switch match's heap came down to. Only the Vulkan
# headers: the check defines the two driver calls the file makes.
add_executable(image-memory-test
    "${CMAKE_CURRENT_SOURCE_DIR}/image_memory_test.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/image_memory.cpp")
target_include_directories(image-memory-test PRIVATE "${MW2_RUNTIME}")
if(TARGET Vulkan::Headers)
    target_link_libraries(image-memory-test PRIVATE Vulkan::Headers)
elseif(TARGET Vulkan::Vulkan)
    target_include_directories(image-memory-test PRIVATE
        $<TARGET_PROPERTY:Vulkan::Vulkan,INTERFACE_INCLUDE_DIRECTORIES>)
endif()
target_compile_definitions(image-memory-test PRIVATE MW2_HAVE_VULKAN=1)
add_test(NAME image-memory COMMAND image-memory-test)

# ---- a texture that found no room, and the Switch's heap -------------------
# When the texture cache makes a texture again that found no memory, how many
# such uploads a frame makes, and when it takes the heap to be short and asks
# how much of it is free (runtime/gpu/vulkan/texture_room.h): the frame a
# console has no memory in cannot be asked for, so the rules are checked here.
add_executable(texture-room-test
    "${CMAKE_CURRENT_SOURCE_DIR}/texture_room_test.cpp")
target_include_directories(texture-room-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME texture-room COMMAND texture-room-test)

# ---- release tag order -----------------------------------------------------
# launcher/version.h decides whether a release is newer than the running build
# (launcher/update.cpp). A tag it cannot read means the launcher never offers
# that release -- which is what happened to this project's own -alpha tags --
# so the order and the refusals are checked here, with no network or launcher.
add_executable(version-test
    "${CMAKE_CURRENT_SOURCE_DIR}/version_test.cpp")
target_include_directories(version-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../launcher")
add_test(NAME version COMMAND version-test)

# ---- what a device sustains ------------------------------------------------
# The rule that holds a run to the frame rate its device keeps and gives it
# the sun's shadows when its frames have room for them (runtime/adaptive.h):
# checked on windows of play as a phone would measure them, since the phones
# it is for -- every chip but the two the project owns -- are not here.
add_executable(adaptive-test
    "${CMAKE_CURRENT_SOURCE_DIR}/adaptive_test.cpp"
    "${MW2_RUNTIME}/adaptive_governor.cpp")
target_include_directories(adaptive-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME adaptive COMMAND adaptive-test)

# ---- the DemonWare lobby stand-in ------------------------------------------
# What MW3's multiplayer logs on to instead of its publisher's servers
# (runtime/online/demonware.cpp): the stream's framing, the player's files read
# back whole and kept in the player's own folder, the playlists as the
# aggregate the title inflates, and that bytes which are not the protocol end
# the connection or the task without a read past them or a file written.
add_executable(demonware-test
    "${CMAKE_CURRENT_SOURCE_DIR}/demonware_test.cpp"
    "${MW2_RUNTIME}/online/demonware.cpp"
    "${MW2_RUNTIME}/kernel/durable.cpp")
target_include_directories(demonware-test PRIVATE "${MW2_RUNTIME}" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
add_test(NAME demonware COMMAND demonware-test)
# The same as Advanced Warfare's title update 17 builds it, which asks for the
# publisher's files under names of its own (social_tu20.cfg,
# playlists_tu20.aggr).
add_executable(demonware-aw17-test
    "${CMAKE_CURRENT_SOURCE_DIR}/demonware_test.cpp"
    "${MW2_RUNTIME}/online/demonware.cpp"
    "${MW2_RUNTIME}/kernel/durable.cpp")
target_include_directories(demonware-aw17-test PRIVATE "${MW2_RUNTIME}" "${CMAKE_CURRENT_SOURCE_DIR}/stubs")
target_compile_definitions(demonware-aw17-test PRIVATE AW_TITLE_MP=1 AW_TITLE_TU17=1)
add_test(NAME demonware-aw17 COMMAND demonware-aw17-test)

# ---- the pipeline cache between runs ---------------------------------------
# Whether the driver's pipeline cache is kept for the next run, by GPU and Mali
# driver release, and that a blob read back reaches the driver only when its
# VkPipelineCacheHeaderVersionOne names this device
# (runtime/gpu/vulkan/pipeline_cache_rules.h): no Mali phone is here to say so.
add_executable(pipeline-cache-test
    "${CMAKE_CURRENT_SOURCE_DIR}/pipeline_cache_test.cpp")
target_include_directories(pipeline-cache-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME pipeline-cache COMMAND pipeline-cache-test)

# ---- the Switch's clocks ---------------------------------------------------
# Which clocks the game asks the Switch for (runtime/switch/clock_choice.h):
# none by default, Nintendo's highest or the overclock only when the player
# chose them, and the console's own rates back at exit, the dock's or the
# hand's as the console is then. A console is not needed to say so.
add_executable(clock-choice-test
    "${CMAKE_CURRENT_SOURCE_DIR}/clock_choice_test.cpp")
target_include_directories(clock-choice-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME clock-choice COMMAND clock-choice-test)

# ---- the least anisotropy in Advanced Warfare ------------------------------
# MW2_ANISOTROPY as r_texFilterAnisoMin's default, in the registration's own
# packing of an integer's value and range (runtime/texture_filtering.h).
add_executable(anisotropy-test
    "${CMAKE_CURRENT_SOURCE_DIR}/anisotropy_test.cpp")
target_include_directories(anisotropy-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME anisotropy COMMAND anisotropy-test)

# ---- the temporary CPU boost -----------------------------------------------
# When the game takes the Switch's CPU to Nintendo's highest on its own and
# when it gives the console's own back (runtime/load_boost.h): at the start-up,
# a level's loading screen and a movie that takes the screen, never in play and
# never for a movie over the world, two seconds at least, within a second of
# the end, the CPU alone and never above MW2_CLOCKS=max's rate, nothing with
# the player's own choice; what a movie is (Bink's header); play as the
# renderer counts it. A recorded run of the campaign's Induction drives it.
add_executable(load-boost-test
    "${CMAKE_CURRENT_SOURCE_DIR}/load_boost_test.cpp")
target_include_directories(load-boost-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME load-boost COMMAND load-boost-test)

# ---- the HOME menu and the clocks the game holds -----------------------------
# When the game lets the system suspend it behind the HOME menu
# (runtime/switch/home_watch.h): only once what the boosts hold is given back
# and read back, never counted in front there, in front again within a tenth
# of a second of the return; against a model of the system's applet manager,
# and where a system suspends late, says otherwise or never suspends.
add_executable(home-watch-test
    "${CMAKE_CURRENT_SOURCE_DIR}/home_watch_test.cpp")
target_include_directories(home-watch-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME home-watch COMMAND home-watch-test)

# ---- the audio mixer's timing and its thread's placement --------------------
# What MW2_MIXER_LOG says a second at a time (runtime/mixer_timing.h): a frame
# late past one frame, put where its time went (the thread started it late, the
# callback ran, the callback was off its core), the gaps of silence in the mix;
# and what MW2_MIXER_PRIORITY, MW2_MIXER_CORE and MW2_AUDIO_LOAD_CUSHION take.
add_executable(mixer-timing-test
    "${CMAKE_CURRENT_SOURCE_DIR}/mixer_timing_test.cpp")
target_include_directories(mixer-timing-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME mixer-timing COMMAND mixer-timing-test)

# ---- a film's file read ahead of the title ----------------------------------
# MW2_FILM_READAHEAD (runtime/film_ahead.h): a film with sound read ahead on a
# thread of its own, a window of it in memory that follows the title's reads;
# the file's bytes and only them, each piece read once, the window's size kept,
# a jump and the file's end, a card that answers short, a window closed while
# its thread reads.
add_executable(film-ahead-test
    "${CMAKE_CURRENT_SOURCE_DIR}/film_ahead_test.cpp")
target_include_directories(film-ahead-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME film-ahead COMMAND film-ahead-test)

# ---- the log's queue to the card ---------------------------------------------
# MW2_LOG_QUEUE (runtime/log_queue.h): the lines a thread logs go to memory and
# a thread of the log's writes them out; what is put comes out whole and in
# order round the ring's end, a put that does not fit is left out whole and
# counted, the room comes back only once the writer has the bytes, and a
# thread putting while another takes loses no line and cuts none.
add_executable(log-queue-test
    "${CMAKE_CURRENT_SOURCE_DIR}/log_queue_test.cpp")
target_include_directories(log-queue-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME log-queue COMMAND log-queue-test)

# ---- the Switch's zone of large pieces --------------------------------------
# Where the Switch's large allocations go (runtime/switch/heap_zone.h): from the
# heap's end downwards in whole granules, a hole taking the next piece of its
# size, the lowest free granules back to malloc at once. The zone touches no
# memory, so its rules run here; the heap that fragmented is a console's.
add_executable(heap-zone-test
    "${CMAKE_CURRENT_SOURCE_DIR}/heap_zone_test.cpp")
target_include_directories(heap-zone-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME heap-zone COMMAND heap-zone-test)

# ---- a dead lobby's disconnect packet ---------------------------------------
# Advanced Warfare's disc multiplayer (runtime/aw_stale_disconnect.h): which of
# the packets its server sends nobody reads, that such a packet's address
# answers for one arriving packet and no more, and for a minute at most. The
# fault itself needs the title; the rules do not.
add_executable(stale-disconnect-test
    "${CMAKE_CURRENT_SOURCE_DIR}/stale_disconnect_test.cpp")
target_include_directories(stale-disconnect-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME stale-disconnect COMMAND stale-disconnect-test)

# ---- the warm-up's recorded pipelines and the Switch's heap -----------------
# When the warm-up of a previous run's recorded pipelines asks how much of the
# Switch's heap is free (runtime/gpu/vulkan/warmup_floor.h): seldom, and never
# for a pipeline that is there already -- the asking is every free piece of
# the heap walked under malloc's lock, and asked for each of a player's 31,402
# records it was three minutes of every start (4 Dec 2026). The rules alone
# first; then the renderer's own warm-up (renderer_pipelines.cpp, compiled as
# the Switch compiles it, with the Vulkan headers and nothing of a driver)
# fed lists the check writes, a list a process: one whose pipelines are there,
# one shaped as that player's, one that does not fit under the floor, and one
# with the floor switched off.
add_executable(warmup-floor-test
    "${CMAKE_CURRENT_SOURCE_DIR}/warmup_floor_test.cpp")
target_include_directories(warmup-floor-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME warmup-floor COMMAND warmup-floor-test)
add_executable(warmup-list-test
    "${CMAKE_CURRENT_SOURCE_DIR}/warmup_list_test.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/renderer_pipelines.cpp")
target_include_directories(warmup-list-test PRIVATE "${MW2_RUNTIME}")
if(TARGET Vulkan::Headers)
    target_link_libraries(warmup-list-test PRIVATE Vulkan::Headers)
elseif(TARGET Vulkan::Vulkan)
    target_include_directories(warmup-list-test PRIVATE
        $<TARGET_PROPERTY:Vulkan::Vulkan,INTERFACE_INCLUDE_DIRECTORIES>)
endif()
target_compile_definitions(warmup-list-test PRIVATE MW2_HAVE_VULKAN=1 MW2_SWITCH=1)
find_package(Threads)
if(Threads_FOUND)
    target_link_libraries(warmup-floor-test PRIVATE Threads::Threads)
    target_link_libraries(warmup-list-test PRIVATE Threads::Threads)
    target_link_libraries(film-ahead-test PRIVATE Threads::Threads)
    target_link_libraries(log-queue-test PRIVATE Threads::Threads)
endif()
add_test(NAME warmup-list-there COMMAND warmup-list-test there)
add_test(NAME warmup-list-player COMMAND warmup-list-test player)
add_test(NAME warmup-list-floor COMMAND warmup-list-test floor)
add_test(NAME warmup-list-off COMMAND warmup-list-test off)

# ---- a draw wholly outside the view --------------------------------------------
# MW2_VIEW_CULL's arithmetic (runtime/gpu/view_cull.cpp) against vertex programs
# run another way: tests/data/view_cull.vectors is tools/view_cull_vectors.py's
# output -- programs of no title in the microcode's own encoding, their
# constants, vertices as a console holds them and the position
# tools/xenos_vertex_eval.py gives each in 32-bit arithmetic. A program whose
# position is affine in one fetched element is taken and any other refused;
# the cull's rows give the evaluator's x, y and w at every vertex to within the
# cull's own bound; a run of vertices beyond one plane is left out, and the
# same run with one vertex inside every plane is kept.
add_executable(view-cull-test
    "${CMAKE_CURRENT_SOURCE_DIR}/view_cull_test.cpp"
    "${MW2_RUNTIME}/gpu/view_cull.cpp")
target_include_directories(view-cull-test PRIVATE "${MW2_RUNTIME}")
target_compile_definitions(view-cull-test PRIVATE
    VIEW_CULL_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/data/view_cull.vectors")
add_test(NAME view-cull COMMAND view-cull-test)

# ---- the title's scene draws into its frame, at the scene's size ---------------
# MW2_POST_SCENE's rule (runtime/gpu/vulkan/post_scene.h): which draws of a
# frame are drawn in the scene's part and where the one stretch over the frame
# comes, and the viewport and scissor taken from the frame's pixels to the
# part's. Off, every draw is the frame's and no rectangle is rewritten. The
# images and the chip's time are a console's.
add_executable(post-scene-test
    "${CMAKE_CURRENT_SOURCE_DIR}/post_scene_test.cpp")
target_include_directories(post-scene-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME post-scene COMMAND post-scene-test)

# ---- what a frame of play gives the chip on the Switch -------------------------
# MW2_SCENE_DYNAMIC's pace (runtime/scene_pace.h): a window the chip held
# nothing up of gives the chip its own period, one it held is its period less
# the renderer's wait for it; the median of five windows, between the
# display's period and a twentieth of a second; and the chip's time at another
# share of the scene by the share measured to be its pixels. The console's
# windows of December 2026 are fed to it. The stepper itself is a console's.
add_executable(scene-pace-test
    "${CMAKE_CURRENT_SOURCE_DIR}/scene_pace_test.cpp")
target_include_directories(scene-pace-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME scene-pace COMMAND scene-pace-test)

# ---- a vertex shader made for the pixel shader it is drawn with ----------------
# MW2_LEAN_VS's modules (shader::form, runtime/gpu/vulkan/shader_translator.h):
# the form that names every part is the module that fits everything, word for
# word; any other declares the outputs its form names and no others, stores to
# nothing else and is the shorter; leaving the window transform out takes the
# same code from every form; and the pixel module made to take no record is
# refused a program that writes a colour. The programs are the view cull's
# vectors' and three put together in the check. What a form is worth on the
# chip is a console's to say.
add_executable(shader-forms-test
    "${CMAKE_CURRENT_SOURCE_DIR}/shader_forms_test.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/shader_translator.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/spirv.cpp")
target_include_directories(shader-forms-test PRIVATE "${MW2_RUNTIME}")
target_compile_definitions(shader-forms-test PRIVATE
    VIEW_CULL_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/data/view_cull.vectors")
add_test(NAME shader-forms COMMAND shader-forms-test)

# The signed fields of packed vertex formats are extracted directly, with
# the same exact conversion and normalisation for every field value.
add_executable(shader-vertex-test
    "${CMAKE_CURRENT_SOURCE_DIR}/shader_vertex_test.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/shader_translator.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/spirv.cpp")
target_include_directories(shader-vertex-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME shader-vertex COMMAND shader-vertex-test)

# ---- the order the shader workers and the optimiser take their jobs in -------
# runtime/gpu/vulkan/job_order.h: a shader a draw waits for, newest first, then
# a vertex shader's form (MW2_LEAN_VS), then the load's; a fast link's
# optimised link ahead of every form's pipeline. And the drop pod's queue as
# the console's log has it: however many forms are asked for, a fast link --
# on the console drawn without colour until then -- waits at most one link
# longer than it would without them.
add_executable(job-order-test "${CMAKE_CURRENT_SOURCE_DIR}/job_order_test.cpp")
target_include_directories(job-order-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME job-order COMMAND job-order-test)
if(WIN32)
    # The same rule the game is linked with: no C++ runtime beside the
    # executable. Without it a check that pulls in one more libstdc++ symbol
    # than the shell's PATH can supply -- a std::filesystem one, say -- fails at
    # process start (0xc0000139) instead of failing on the code under test, and
    # a check that never starts looks like a check that never ran.
    target_link_options(durable-test PRIVATE -static)
    target_link_options(achievements-test PRIVATE -static)
    target_link_options(log-test PRIVATE -static)
    target_link_options(bc-test PRIVATE -static)
    target_link_options(volume-test PRIVATE -static)
    target_link_options(image-memory-test PRIVATE -static)
    target_link_options(texture-room-test PRIVATE -static)
    target_link_options(version-test PRIVATE -static)
    target_link_options(demonware-test PRIVATE -static)
    target_link_options(demonware-aw17-test PRIVATE -static)
    target_link_options(pipeline-cache-test PRIVATE -static)
    target_link_options(clock-choice-test PRIVATE -static)
    target_link_options(anisotropy-test PRIVATE -static)
    target_link_options(load-boost-test PRIVATE -static)
    target_link_options(mixer-timing-test PRIVATE -static)
    target_link_options(heap-zone-test PRIVATE -static)
    target_link_options(stale-disconnect-test PRIVATE -static)
    target_link_options(warmup-floor-test PRIVATE -static)
    target_link_options(warmup-list-test PRIVATE -static)
    target_link_options(film-ahead-test PRIVATE -static)
    target_link_options(log-queue-test PRIVATE -static)
    target_link_options(view-cull-test PRIVATE -static)
    target_link_options(shader-forms-test PRIVATE -static)
    target_link_options(shader-vertex-test PRIVATE -static)
    target_link_options(job-order-test PRIVATE -static)
endif()
