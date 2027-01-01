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

# ---- save packages ---------------------------------------------------------
# A save cut off between the title emptying its package and closing it (HOME
# close, power loss, a crash) is replaced by the previous one on the next run;
# a closed save, a first save and a backup that is not a package are left alone.
add_executable(save-package-test
    "${CMAKE_CURRENT_SOURCE_DIR}/save_package_test.cpp"
    "${MW2_RUNTIME}/kernel/durable.cpp")
target_include_directories(save-package-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME save_package COMMAND save-package-test)

# ---- the installer's readers on files that lead in a circle ----------------
# A title update's package whose blocks lead back to themselves is refused, and
# a disc image whose folders hold each other is listed once (launcher/
# package.cpp, launcher/disc.cpp).
add_executable(update-package-test
    "${CMAKE_CURRENT_SOURCE_DIR}/update_package_test.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../launcher/package.cpp")
target_include_directories(update-package-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
add_test(NAME update-package COMMAND update-package-test)
add_executable(disc-image-test
    "${CMAKE_CURRENT_SOURCE_DIR}/disc_image_test.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../launcher/disc.cpp")
target_include_directories(disc-image-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
add_test(NAME disc-image COMMAND disc-image-test)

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

# ---- when a draw keeps a texture slot's answer ------------------------------
# Across the end of a segment as well as within it (runtime/gpu/vulkan/
# texture_answer.h, MW2_TEXTURE_KEEP): what ends an answer and what it is owed.
add_executable(texture-answer-test
    "${CMAKE_CURRENT_SOURCE_DIR}/texture_answer_test.cpp")
target_include_directories(texture-answer-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME texture-answer COMMAND texture-answer-test)

# ---- the sixteens of pages the write watch asks at once ---------------------
# MW2_WATCH_WIDE's walk over a range (runtime/gpu/watch_wide.h): the same
# answer as a page at a time for every range and written page, no sixteen
# outside the range, and no page asked alone in a range of sixteen or more
# with nothing written. The tables themselves are the console's
# (runtime/gpu/memory_watch.cpp).
add_executable(watch-wide-test
    "${CMAKE_CURRENT_SOURCE_DIR}/watch_wide_test.cpp")
target_include_directories(watch-wide-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME watch-wide COMMAND watch-wide-test)

# ---- the alternation of the levers inside one launch ------------------------
# MW2_LEVER_ALTERNATE (runtime/gpu/lever_alternator.h): the window each arm
# gets, and that nothing flips before the first window has run.
add_executable(lever-alternator-test
    "${CMAKE_CURRENT_SOURCE_DIR}/lever_alternator_test.cpp")
target_include_directories(lever-alternator-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME lever-alternator COMMAND lever-alternator-test)

# ---- which of the thread and the chip holds the frames back ----------------
# MW2_BALANCE's rule (runtime/gpu/vulkan/balance_side.h): a fifth over the
# other's time in two windows of play in a row changes the side. The Switch's
# programs have it on by default, so the rule is checked here on the times the
# console measured.
add_executable(balance-side-test
    "${CMAKE_CURRENT_SOURCE_DIR}/balance_side_test.cpp")
target_include_directories(balance-side-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME balance-side COMMAND balance-side-test)

# ---- the switches the Switch's programs turn on by themselves ---------------
# horizon::ApplyDefaults (runtime/switch/system_switch.cpp) is built for the
# console alone, so its text is read here: the campaign's half and the
# multiplayer's (AW_TITLE_MP), then .env and the defaults in the start's order.
# MW2_BALANCE is on in the campaign, MW2_INDEX_CACHE in multiplayer and
# MW2_TEXTURE_DESTROYER in both, 0 in .env turns each off, and the cull stays
# off in multiplayer.
add_executable(switch-defaults-test
    "${CMAKE_CURRENT_SOURCE_DIR}/switch_defaults_test.cpp"
    "${MW2_RUNTIME}/settings.cpp")
target_include_directories(switch-defaults-test PRIVATE "${MW2_RUNTIME}")
target_compile_definitions(switch-defaults-test PRIVATE
    SWITCH_SYSTEM_SOURCE="${MW2_RUNTIME}/switch/system_switch.cpp")
add_test(NAME switch-defaults COMMAND switch-defaults-test)

# ---- a .env saved with a byte order mark ------------------------------------
# A PC editor's "UTF-8 with BOM" puts EF BB BF in front of the first line of
# .env; that line's switch must still be read (runtime/settings.cpp).
add_executable(settings-bom-test
    "${CMAKE_CURRENT_SOURCE_DIR}/settings_bom_test.cpp"
    "${MW2_RUNTIME}/settings.cpp")
target_include_directories(settings-bom-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME settings-bom COMMAND settings-bom-test)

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
# And how its file is written (runtime/gpu/vulkan/cache_file.h): a run that
# ends at any operation of the write, or a write that is given up or fails,
# leaves the next start a whole cache, the old one or the new -- on files in
# memory that can end a run anywhere, and on this machine's own.
add_executable(pipeline-cache-test
    "${CMAKE_CURRENT_SOURCE_DIR}/pipeline_cache_test.cpp"
    "${MW2_RUNTIME}/kernel/durable.cpp")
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

# ---- a map's tiny fixed models -----------------------------------------------
# MW2_SMALL_MODELS: how tall a model is on the screen against the distance the
# engine hands over for it (runtime/small_models.h).
add_executable(small-models-test
    "${CMAKE_CURRENT_SOURCE_DIR}/small_models_test.cpp")
target_include_directories(small-models-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME small-models COMMAND small-models-test)

# The display's colour table as a curve (runtime/gpu/vulkan/colour_curve.h).
add_executable(colour-curve-test
    "${CMAKE_CURRENT_SOURCE_DIR}/colour_curve_test.cpp")
target_include_directories(colour-curve-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME colour-curve COMMAND colour-curve-test)

# ---- how often the title decides what to stream -----------------------------
# MW2_STREAM_EVERY (runtime/stream_rate.h).
add_executable(stream-rate-test
    "${CMAKE_CURRENT_SOURCE_DIR}/stream_rate_test.cpp")
target_include_directories(stream-rate-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME stream-rate COMMAND stream-rate-test)

# ---- the walk of a map's tree of boxes ---------------------------------------
# Which surfaces and models of a made-up map runtime/box_tree_cull.h finds in a
# view, against the engine's own way of asking, a plane at a time.
add_executable(box-tree-cull-test
    "${CMAKE_CURRENT_SOURCE_DIR}/box_tree_cull_test.cpp")
target_include_directories(box-tree-cull-test PRIVATE "${MW2_RUNTIME}")
target_compile_options(box-tree-cull-test PRIVATE -ffp-contract=off)
add_test(NAME box-tree-cull COMMAND box-tree-cull-test)

# The order of the streamed images by priority (runtime/priority_sort.h)
# against std::sort with the title's own comparison.
add_executable(priority-sort-test
    "${CMAKE_CURRENT_SOURCE_DIR}/priority_sort_test.cpp")
target_include_directories(priority-sort-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME priority-sort COMMAND priority-sort-test)

# ---- the least anisotropy in Advanced Warfare ------------------------------
# MW2_ANISOTROPY as r_texFilterAnisoMin's default, in the registration's own
# packing of an integer's value and range (runtime/texture_filtering.h).
add_executable(anisotropy-test
    "${CMAKE_CURRENT_SOURCE_DIR}/anisotropy_test.cpp")
target_include_directories(anisotropy-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME anisotropy COMMAND anisotropy-test)

# ---- D3D's Clear of part of a colour surface ---------------------------------
# How much of a colour image the depth-only rectangle of a Clear clears, whole
# or in part (runtime/gpu/vulkan/aliased_clear.h).
add_executable(aliased-clear-test
    "${CMAKE_CURRENT_SOURCE_DIR}/aliased_clear_test.cpp")
target_include_directories(aliased-clear-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME aliased-clear COMMAND aliased-clear-test)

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

# ---- a job's lock on the worker the database thread waits for ---------------
# Advanced Warfare's campaign (runtime/aw_gate_job.h): three threads set up as
# a stalled Save and Quit's were finish when the job takes its lock by the
# rule and do not when it waits for it as the title's does, and on any other
# hardware thread the job runs untouched. The stall itself needs the title;
# the rule does not.
add_executable(gate-job-test
    "${CMAKE_CURRENT_SOURCE_DIR}/gate_job_test.cpp")
target_include_directories(gate-job-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME gate-job COMMAND gate-job-test)

# ---- how the Switch's recompiled code is built -------------------------------
# tools/direct_calls.py makes the calls between the title's functions direct
# where nothing hooks the callee: its rewrite on a made tree, that every way
# the runtime's sources define a guest function is one the tool reads (a hook
# it would miss fails here, and there does not link), and the link itself with
# this machine's compiler. tools/local_registers.py keeps in locals the
# registers no other function can see: by hand, and made-up titles compiled
# both ways and run. tools/single_floats.py does operations in single
# precision: by hand, and the same way. Then the counters' runtime of the build that
# records a profile on the console (switch/pgo/counters.cpp): llvm-profdata
# reads what it writes and finds compiler-rt's counts in it, and
# switch/pgo/pgo_check.py refuses a profile of other code. That one needs
# clang 18 and llvm-profdata 18 on Linux, and is skipped where they are not.
find_package(Python3 COMPONENTS Interpreter)
if(NOT Python3_EXECUTABLE)
    set(Python3_EXECUTABLE python3)
endif()
add_test(NAME direct-calls COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/direct_calls_test.py")
add_test(NAME local-registers COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/local_registers_test.py")
add_test(NAME single-floats COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/single_floats_test.py")
add_test(NAME pgo-counters COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/pgo_counters_test.py")
set_tests_properties(pgo-counters PROPERTIES SKIP_RETURN_CODE 77)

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
    target_link_libraries(gate-job-test PRIVATE Threads::Threads)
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

# The interpolators a pixel program can still see, which are the ones a vertex
# shader's form writes (runtime/gpu/vulkan/interpolator_live.h): a register is
# none only where every way to each read of it writes it first. Programs in the
# microcode's own encoding: partial, predicated and relative writes, blocks
# that may not run, jumps, loops and what each operation reads.
add_executable(interpolator-live-test
    "${CMAKE_CURRENT_SOURCE_DIR}/interpolator_live_test.cpp")
target_include_directories(interpolator-live-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME interpolator-live COMMAND interpolator-live-test)

# The signed fields of packed vertex formats are extracted directly, with
# the same exact conversion and normalisation for every field value.
add_executable(shader-vertex-test
    "${CMAKE_CURRENT_SOURCE_DIR}/shader_vertex_test.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/shader_translator.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/spirv.cpp")
target_include_directories(shader-vertex-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME shader-vertex COMMAND shader-vertex-test)

# ---- a GPU experiment that begins some way into the run -------------------------
# MW2_GPU_EXPERIMENT_AFTER's rule (runtime/gpu/vulkan/experiment_gate.h): no
# delay is the experiment from the first draw, as before; with one, nothing
# until the first frame at or past it, which is said once.
add_executable(experiment-gate-test
    "${CMAKE_CURRENT_SOURCE_DIR}/experiment_gate_test.cpp")
target_include_directories(experiment-gate-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME experiment-gate COMMAND experiment-gate-test)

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

# ---- idle XMA decoders -------------------------------------------------------
# runtime/apu/decoder_pool.h: a sound takes a decoder that was opened for its
# rate and channels or none, and no two sounds hold the same one.
add_executable(decoder-pool-test "${CMAKE_CURRENT_SOURCE_DIR}/decoder_pool_test.cpp")
target_include_directories(decoder-pool-test PRIVATE "${MW2_RUNTIME}")
if(Threads_FOUND)
    target_link_libraries(decoder-pool-test PRIVATE Threads::Threads)
endif()
add_test(NAME decoder-pool COMMAND decoder-pool-test)

# ---- the recorder's queue, its thread run for real ---------------------------
# Every call is made once and in order, a sleeping recorder is woken by what is
# due, and a thread waiting for a call is woken by that one
# (runtime/gpu/vulkan/recorder.cpp, whose sleep is the system's own wait on an
# address: runtime/word_wait.h). A lost wake is a wait for ever, which the
# test's own watchdog fails. It calls nothing of Vulkan: the headers are enough.
find_package(Threads REQUIRED)
add_executable(recorder-test
    "${CMAKE_CURRENT_SOURCE_DIR}/recorder_test.cpp"
    "${MW2_RUNTIME}/gpu/vulkan/recorder.cpp"
    "${MW2_RUNTIME}/word_wait.cpp")
target_compile_definitions(recorder-test PRIVATE MW2_HAVE_VULKAN=1)
target_include_directories(recorder-test PRIVATE "${MW2_RUNTIME}" "${MW2_RUNTIME}/gpu/vulkan")
target_link_libraries(recorder-test PRIVATE Threads::Threads)
if(TARGET Vulkan::Headers)
    target_link_libraries(recorder-test PRIVATE Vulkan::Headers)
elseif(TARGET Vulkan::Vulkan)
    target_include_directories(recorder-test PRIVATE
        $<TARGET_PROPERTY:Vulkan::Vulkan,INTERFACE_INCLUDE_DIRECTORIES>)
endif()
add_test(NAME recorder COMMAND recorder-test)
set_tests_properties(recorder PROPERTIES TIMEOUT 180)

# ---- the boundaries the recorder waits at ------------------------------------
# runtime/gpu/vulkan/segment_gate.h: the first decision stands, whichever
# thread makes it, and the recorder is told it however late it comes.
add_executable(segment-gate-test
    "${CMAKE_CURRENT_SOURCE_DIR}/segment_gate_test.cpp"
    "${MW2_RUNTIME}/word_wait.cpp")
target_include_directories(segment-gate-test PRIVATE "${MW2_RUNTIME}")
target_link_libraries(segment-gate-test PRIVATE Threads::Threads)
add_test(NAME segment-gate COMMAND segment-gate-test)
set_tests_properties(segment-gate PROPERTIES TIMEOUT 120)

# ---- D3D's wait for the command processor's reports --------------------------
# runtime/gpu/arena.cpp: a report wakes whoever waits for it, though one that
# nobody waits for wakes nobody, and a wait nothing ends is as long as asked.
add_executable(arena-progress-test
    "${CMAKE_CURRENT_SOURCE_DIR}/arena_progress_test.cpp"
    "${MW2_RUNTIME}/gpu/arena.cpp")
target_include_directories(arena-progress-test PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stubs" "${MW2_RUNTIME}")
target_link_libraries(arena-progress-test PRIVATE Threads::Threads)
add_test(NAME arena-progress COMMAND arena-progress-test)
set_tests_properties(arena-progress PROPERTIES TIMEOUT 120)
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
    target_link_options(gate-job-test PRIVATE -static)
    target_link_options(warmup-floor-test PRIVATE -static)
    target_link_options(warmup-list-test PRIVATE -static)
    target_link_options(film-ahead-test PRIVATE -static)
    target_link_options(log-queue-test PRIVATE -static)
    target_link_options(view-cull-test PRIVATE -static)
    target_link_options(shader-forms-test PRIVATE -static)
    target_link_options(shader-vertex-test PRIVATE -static)
    target_link_options(job-order-test PRIVATE -static)
    target_link_options(decoder-pool-test PRIVATE -static)
    target_link_options(experiment-gate-test PRIVATE -static)
endif()

# ---- the title's launch data, the notice, "Unlock everything" ----------------
# What Sys_Error leaves for the next start ("e<message>" at +4 of 1016 bytes),
# what the player is told when the game asks to be started again, next.txt's
# two lines, and the line the campaign sends to open every mission
# (runtime/install/launch_data.h, runtime/campaign_unlock.h).
add_executable(launch-data-test
    "${CMAKE_CURRENT_SOURCE_DIR}/launch_data_test.cpp")
target_include_directories(launch-data-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME launch-data COMMAND launch-data-test)

# ---- the console script's clock ----------------------------------------------
# console::Elapsed() is asked first by console::Pump, before any Take or
# RunNow, and "Unlock everything" fires at 22 s on it (runtime/console_queue.cpp).
add_executable(console-clock-test
    "${CMAKE_CURRENT_SOURCE_DIR}/console_clock_test.cpp"
    "${MW2_RUNTIME}/console_queue.cpp")
target_include_directories(console-clock-test PRIVATE "${MW2_RUNTIME}")
add_test(NAME console-clock COMMAND console-clock-test)

# ---- the dirty marks of the guest's stores, AW_NX_SP_UNMARKED off and on -------
# runtime/mmio_hook.h as each console compiles it: a store at an offset from r1
# clears its page's byte of mw2_dirty without the option and leaves it alone
# with it, every other store clears it, and the check of a stack's address
# (runtime/kernel/guest_stack.h) speaks once, with the option, of a stack that
# reaches the memory the watch reads. The header's stores are GNU C.
if(NOT MSVC)
    foreach(console SWITCH SWITCH2)
        foreach(unmarked 0 1)
            string(TOLOWER "${console}" sp_name)
            set(sp_name "sp-stores-${sp_name}-${unmarked}")
            add_executable(${sp_name}-test "${CMAKE_CURRENT_SOURCE_DIR}/sp_unmarked_test.cpp")
            target_include_directories(${sp_name}-test PRIVATE "${MW2_RUNTIME}")
            target_compile_definitions(${sp_name}-test PRIVATE __SWITCH__=1)
            if(console STREQUAL "SWITCH2")
                target_compile_definitions(${sp_name}-test PRIVATE __SWITCH2__=1)
            endif()
            if(unmarked)
                target_compile_definitions(${sp_name}-test PRIVATE AW_NX_SP_UNMARKED=1)
            endif()
        endforeach()
    endforeach()
    # One call a line, unindented: the CI counts `^add_test(` lines.
add_test(NAME sp-stores-switch-0 COMMAND sp-stores-switch-0-test)
add_test(NAME sp-stores-switch-1 COMMAND sp-stores-switch-1-test)
add_test(NAME sp-stores-switch2-0 COMMAND sp-stores-switch2-0-test)
add_test(NAME sp-stores-switch2-1 COMMAND sp-stores-switch2-1-test)
endif()

# ---- the Switch launcher's .env -----------------------------------------------
# switch/launcher/env_file.h: the player's settings survive a save that does not
# finish (a full SD card, or the power going part-way), and a save stopped
# between its renames is found again. POSIX only: the test stops writes with
# RLIMIT_FSIZE.
if(NOT WIN32)
add_executable(launcher-env-test "${CMAKE_CURRENT_SOURCE_DIR}/launcher_env_test.cpp")
target_include_directories(launcher-env-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../switch/launcher")
add_test(NAME launcher-env COMMAND launcher-env-test)
endif()

# ---- the Switch launcher's package scan ---------------------------------------
# switch/launcher/content.cpp on packages made in the test: whole ones are
# counted, ones cut short (a stopped copy, a `.part` left by losing power) are
# not, as the runtime will not open them. It reads folders with <dirent.h>.
if(NOT WIN32)
add_executable(launcher-content-test
    "${CMAKE_CURRENT_SOURCE_DIR}/launcher_content_test.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../switch/launcher/content.cpp")
target_include_directories(launcher-content-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../switch/launcher")
add_test(NAME launcher-content COMMAND launcher-content-test)
endif()

# ---- another thread's stack, from a stall dump ------------------------------
# The stall watch and the hang monitor ask each thread for its stack with a
# signal (runtime/thread_sample.h). The thread may be inside the allocator, or
# writing to a full stderr pipe, when it is asked: its answer may neither
# allocate nor print, or the thread never comes back and the game stops (the
# ANR of 27 Dec on the phone, BACKLOG). The test puts its own lock into malloc,
# so it needs glibc's (__libc_malloc), and walks frame pointers, as the game is
# built with; without shrink-wrapping, so the functions it stops in have made
# their frame records by the time they are stopped (x86-64 has no link register
# to fall back on, as the phone's arm64 has). Linux only: the Switch pauses a
# thread with a system call instead (runtime/switch/crash_switch.cpp).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
add_executable(thread-sample-test "${CMAKE_CURRENT_SOURCE_DIR}/thread_sample_test.cpp")
target_include_directories(thread-sample-test PRIVATE "${MW2_RUNTIME}")
target_compile_options(thread-sample-test PRIVATE -fno-omit-frame-pointer -fno-shrink-wrap)
set_target_properties(thread-sample-test PROPERTIES ENABLE_EXPORTS ON)
find_package(Threads REQUIRED)
target_link_libraries(thread-sample-test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
add_test(NAME thread-sample COMMAND thread-sample-test)
endif()
