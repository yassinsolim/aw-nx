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

# ---- how the recompiled code reaches guest memory ---------------------------
# The forms runtime/mmio_hook.h gives the recompiled code's loads and stores
# (docs/guest-memory.md), on code of the checks' own in the form the
# recompiler writes (guest_form/raw) as switch/mark_stores.sh leaves it
# (guest_form/tree): the tree is compiled once for each form, its functions
# under the form's name, and guest_form_test.cpp runs every one of them on
# the same registers and memory and holds what they leave against each other,
# with the bytes of the Switch's memory watch the stores clear. The second
# check runs the script on raw and wants tree. Linux only: the recompiler's
# code is written with ELF aliases, and the script is bash's and GNU sed's.
if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    set(GUEST_FORM "${CMAKE_CURRENT_SOURCE_DIR}/guest_form")
    add_executable(guest-form-test "${CMAKE_CURRENT_SOURCE_DIR}/guest_form_test.cpp")
    target_include_directories(guest-form-test PRIVATE "${GUEST_FORM}/tree" "${GUEST_FORM}")
    target_link_libraries(guest-form-test PRIVATE Threads::Threads)
    # One form: the tree's code, its header and its marker under the form's
    # name, compiled with the definitions given and mmio_hook.h in front, as
    # the game's is. guest_form_test.cpp has the same list (GUEST_FORMS).
    function(guest_form name)
        set(folder "${CMAKE_CURRENT_BINARY_DIR}/guest_form/${name}")
        foreach(file ppc_recomp.0.cpp ppc_stores_marked.cpp)
            file(READ "${GUEST_FORM}/tree/${file}" text)
            string(REPLACE "sub_82" "${name}_sub_82" text "${text}")
            string(REPLACE "mw2_ppc_stores_marked" "${name}_ppc_stores_marked" text "${text}")
            file(CONFIGURE OUTPUT "${folder}/${file}" CONTENT "${text}" @ONLY)
        endforeach()
        file(READ "${GUEST_FORM}/ppc_recomp_shared.h" text)
        string(REPLACE "sub_82" "${name}_sub_82" text "${text}")
        file(CONFIGURE OUTPUT "${folder}/ppc_recomp_shared.h" CONTENT "${text}" @ONLY)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${GUEST_FORM}/tree/ppc_recomp.0.cpp" "${GUEST_FORM}/tree/ppc_stores_marked.cpp" "${GUEST_FORM}/ppc_recomp_shared.h")
        add_library(guest-form-${name} OBJECT "${folder}/ppc_recomp.0.cpp" "${folder}/ppc_stores_marked.cpp")
        target_include_directories(guest-form-${name} PRIVATE "${folder}" "${GUEST_FORM}/tree" "${GUEST_FORM}")
        target_compile_options(guest-form-${name} PRIVATE -include "${MW2_RUNTIME}/mmio_hook.h")
        target_compile_definitions(guest-form-${name} PRIVATE ${ARGN})
        target_link_libraries(guest-form-test PRIVATE guest-form-${name})
    endfunction()
    guest_form(written)
    guest_form(marked __SWITCH__)
    guest_form(stack __SWITCH__ MW2_STACK_UNMARKED)
    guest_form(folded __SWITCH__ __SWITCH2__)
    guest_form(folded_stack __SWITCH__ __SWITCH2__ MW2_STACK_UNMARKED)
    guest_form(plain MW2_PLAIN_MEMORY)
    guest_form(marked_plain __SWITCH__ MW2_PLAIN_MEMORY)
    guest_form(stack_plain __SWITCH__ MW2_STACK_UNMARKED MW2_PLAIN_MEMORY)
    guest_form(folded_stack_plain __SWITCH__ __SWITCH2__ MW2_STACK_UNMARKED MW2_PLAIN_MEMORY)
# At the line's start, as every check's registration is: the workflow counts them there.
add_test(NAME guest-form COMMAND guest-form-test)
add_test(NAME guest-form-passes COMMAND python3 -B "${CMAKE_CURRENT_SOURCE_DIR}/guest_form_passes_test.py")
endif()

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
    target_link_options(heap-zone-test PRIVATE -static)
    target_link_options(stale-disconnect-test PRIVATE -static)
endif()
