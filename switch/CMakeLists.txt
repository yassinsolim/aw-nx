# Advanced Warfare for the Nintendo Switch (Horizon, libnx).
#
# A project of its own rather than a branch of the top-level CMakeLists.txt,
# so merges from aw-recomp stay clean. The runtime is compiled here with
# devkitA64's GCC through devkitPro's toolchain file:
#   cmake -S switch -B out/switch-aw -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake
# The recompiled code is a separate clang build (switch/build_ppc.sh ->
# libppc_<title>.a), linked in prebuilt: GCC cannot compile it (clang-only
# builtins) and takes three times as long on what it can.
# The Vulkan driver is Mesa's NVK, built static by switch/build_mesa.sh.
# switch/build.sh runs all three.
cmake_minimum_required(VERSION 3.20)
project(aw_nx C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
if(NOT NINTENDO_SWITCH AND NOT CMAKE_SYSTEM_NAME STREQUAL "NintendoSwitch")
    message(FATAL_ERROR "Configure with -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake")
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# The Nintendo Switch 2: configured with the ounce-devkit's
# $DEVKITPRO/libounce/cmake/Switch2.cmake, which sets NINTENDO_SWITCH2 and
# links libounce for -lnx. NVK is the Switch 2 Horizon Mesa SDK's
# (AW_NX_MESA_SDK: its portlibs/switch2), and the recompiled code is built
# for its cores (switch/ppc with -DAW_NX_SWITCH2=ON). switch/windows/build.ps1
# builds it all under Windows.
if(NINTENDO_SWITCH2)
    set(AW_NX_PPC_FOLDER "switch2-ppc")
    set(AW_NX_MESA_DEFAULT "${DEVKITPRO}/portlibs/switch2")
else()
    set(AW_NX_PPC_FOLDER "switch-ppc")
    set(AW_NX_MESA_DEFAULT "/root/nx/mesa/mesa-unified-install/opt/devkitpro/portlibs/switch")
endif()
set(AW_NX_TITLE "aw" CACHE STRING "aw (campaign), awmp (multiplayer) or awmp17 (multiplayer with title update 17: map packs, Exo Zombies)")
set(AW_NX_PPC_LIBRARY "${ROOT}/out/${AW_NX_PPC_FOLDER}-${AW_NX_TITLE}/libppc_${AW_NX_TITLE}.a"
    CACHE FILEPATH "The recompiled code, from switch/build_ppc.sh")
set(AW_NX_MESA_SDK "${AW_NX_MESA_DEFAULT}"
    CACHE PATH "Static NVK, from switch/build_mesa.sh (the Switch 2's: its Horizon Mesa SDK)")
# devkitA64's tools are MSYS programs under Windows: MSYS turns the POSIX
# paths on their command line into Windows ones, but not those inside an
# @file. The objects, a list longer than Windows takes, go through one; the
# libraries, given by absolute path, stay on the command line.
if(CMAKE_HOST_SYSTEM_NAME MATCHES "MSYS|MINGW|Windows")
    set(CMAKE_C_USE_RESPONSE_FILE_FOR_OBJECTS 1)
    set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_OBJECTS 1)
    set(CMAKE_C_USE_RESPONSE_FILE_FOR_LIBRARIES 0)
    set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_LIBRARIES 0)
endif()
set(AW_NX_MESA_SOURCE "/root/nx/mesa" CACHE PATH "Mesa's checkout, for the Vulkan headers")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" AW_NX_VERSION LIMIT_COUNT 1)
# Not cached, and a change to the file configures again: a build folder kept
# from an earlier release takes the new version with the update.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
option(AW_NX_DIAGNOSTICS "Build the runtime's traces, dumps and reports (runtime/diagnostics.h)" ON)
# MW2_CLOCKS_TURN has the chosen clocks and the console's own take turns in the
# middle of play, to measure a choice: for a console that measures, not for a
# player's (runtime/switch/system_switch.cpp).
option(AW_NX_CLOCKS_TURN "Build MW2_CLOCKS_TURN, the clocks' measuring tool" OFF)

if(AW_NX_TITLE STREQUAL "aw")
    set(PPC_DIR "${ROOT}/ppc_aw")
    set(TITLE_DEFINITIONS MW3_TITLE=1 AW_TITLE=1)
    set(PLAYLISTS "${ROOT}/relay/playlists.info")
    set(NRO_NAME "Call of Duty: Advanced Warfare")
elseif(AW_NX_TITLE STREQUAL "awmp")
    set(PPC_DIR "${ROOT}/ppc_aw_mp")
    set(TITLE_DEFINITIONS MW3_TITLE=1 AW_TITLE=1 AW_TITLE_MP=1)
    set(PLAYLISTS "${ROOT}/relay/playlists_aw.info")
    set(NRO_NAME "Call of Duty: Advanced Warfare MP")
elseif(AW_NX_TITLE STREQUAL "awmp17")
    set(PPC_DIR "${ROOT}/ppc_aw_mp_tu17")
    set(TITLE_DEFINITIONS MW3_TITLE=1 AW_TITLE=1 AW_TITLE_MP=1 AW_TITLE_TU17=1)
    set(PLAYLISTS "${ROOT}/relay/playlists_aw.info")
    set(NRO_NAME "Call of Duty: Advanced Warfare MP (map packs)")
else()
    message(FATAL_ERROR "AW_NX_TITLE must be aw, awmp or awmp17, not '${AW_NX_TITLE}'")
endif()
foreach(required "${PPC_DIR}/ppc_config.h" "${PPC_DIR}/stubs_generated.cpp")
    if(NOT EXISTS "${required}")
        message(FATAL_ERROR "${required} is missing -- run switch/recomp.sh first")
    endif()
endforeach()

# ---- the runtime -----------------------------------------------------------
file(GLOB RUNTIME_SOURCES CONFIGURE_DEPENDS
     "${ROOT}/runtime/*.cpp"
     "${ROOT}/runtime/kernel/*.cpp"
     "${ROOT}/runtime/gpu/*.cpp"
     "${ROOT}/runtime/apu/*.cpp"
     "${ROOT}/runtime/install/*.cpp"
     "${ROOT}/runtime/gpu/vulkan/*.cpp"
     "${ROOT}/runtime/switch/*.cpp"
     "${ROOT}/runtime/switch/*.c"
     "${ROOT}/runtime/switch/*.S")
# x86 only (__builtin_cpu_supports).
list(REMOVE_ITEM RUNTIME_SOURCES "${ROOT}/runtime/cpu_level.cpp")
list(APPEND RUNTIME_SOURCES
     "${ROOT}/launcher/disc.cpp"
     "${ROOT}/runtime/online/service.cpp"
     "${ROOT}/runtime/online/players.cpp"
     "${ROOT}/runtime/online/lan.cpp"
     "${ROOT}/runtime/online/server.cpp"
     "${ROOT}/runtime/online/demonware.cpp"
     "${PPC_DIR}/stubs_generated.cpp")

# awmp17's patcher (runtime/install/xex_patcher_moves.cpp and XenonRecomp's
# sources it takes) is in its libppc_awmp17.a, compiled by clang
# (switch/ppc/CMakeLists.txt); install.cpp sees only its header.
set(XENON "${ROOT}/XenonRecomp")
list(REMOVE_ITEM RUNTIME_SOURCES "${ROOT}/runtime/install/xex_patcher_moves.cpp")

add_executable(aw_nx ${RUNTIME_SOURCES})
set_target_properties(aw_nx PROPERTIES OUTPUT_NAME "${AW_NX_TITLE}" SUFFIX ".elf")

# What this build's shaders come out as (runtime/gpu/vulkan/shader_build.h),
# hashed from the same inputs as the desktop build's.
file(GLOB SHADER_BUILD_INPUTS RELATIVE "${ROOT}" CONFIGURE_DEPENDS
     "${ROOT}/runtime/gpu/vulkan/shader_translator.*"
     "${ROOT}/runtime/gpu/vulkan/spirv.*"
     "${ROOT}/runtime/gpu/vulkan/bindings.h"
     "${ROOT}/runtime/gpu/vulkan/xenos_ucode.h"
     "${ROOT}/runtime/gpu/vulkan/shader_build.*"
     "${ROOT}/runtime/gpu/vulkan/pipeline.*"
     "${ROOT}/launcher/precompile.*"
     "${ROOT}/launcher/zone/*.cpp"
     "${ROOT}/launcher/zone/*.h"
     "${ROOT}/launcher/zone/defs/*.h"
     "${ROOT}/launcher/zone/defs/*.txt"
     "${ROOT}/launcher/zone/defs/assets/*.txt")
list(SORT SHADER_BUILD_INPUTS)
set(shader_build_text "")
foreach(input ${SHADER_BUILD_INPUTS})
    file(SHA256 "${ROOT}/${input}" input_hash)
    string(APPEND shader_build_text "${input} ${input_hash}\n")
endforeach()
string(SHA256 SHADER_BUILD "${shader_build_text}")
set_source_files_properties("${ROOT}/runtime/gpu/vulkan/shader_build.cpp" PROPERTIES
    COMPILE_DEFINITIONS "MW2_SHADER_BUILD=\"${SHADER_BUILD}\"")
# Only copies of one release meet online: the network version is a hash of
# this tag, or of "dev" when it is empty (runtime/version.cpp). The Android
# app's releases are built without one (.github/workflows/android-release-aw.yml),
# so the Switch leaves it empty too and plays with them.
set(AW_NX_RELEASE_TAG "" CACHE STRING "The release tag the network version is made from; empty as the Android app's")
set_source_files_properties("${ROOT}/runtime/version.cpp" PROPERTIES
    COMPILE_DEFINITIONS "MW2_RELEASE_TAG=\"${AW_NX_RELEASE_TAG}\"")

file(READ "${PLAYLISTS}" playlists_hex HEX)
string(LENGTH "${playlists_hex}" playlists_length)
math(EXPR playlists_size "${playlists_length} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," playlists_bytes "${playlists_hex}")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/generated/playlists_data.h" CONTENT
     "// Generated by CMake from ${PLAYLISTS}.\nstatic const unsigned char kPlaylists[] = { ${playlists_bytes} };\nstatic constexpr unsigned kPlaylistsSize = ${playlists_size};\n")

# The executables the runtime agrees to run, as the desktop build reads them.
set(xex_hash_SP "a8b1e99c27d6d03a0b0700e6eada1e7d24ee4b194e3c9fa844f16c25f8376a73")
set(xex_hash_MP "3ef96359f96ee7994e43de70f56a9c2a019d5b841f11318ca2dffdb717b265f8")
if(EXISTS "${ROOT}/aw/tu0/default.xex")
    file(SHA256 "${ROOT}/aw/tu0/default.xex" xex_hash_SP)
endif()
if(EXISTS "${ROOT}/aw/tu0/default_mp.xex")
    file(SHA256 "${ROOT}/aw/tu0/default_mp.xex" xex_hash_MP)
endif()

target_compile_definitions(aw_nx PRIVATE
    ${TITLE_DEFINITIONS}
    MW2_SWITCH=1
    MW2_HAVE_VULKAN=1
    VK_USE_PLATFORM_VI_NN=1
    MW2_TRACE_INDIRECT=1
    MW2_DIAGNOSTICS=$<IF:$<BOOL:${AW_NX_DIAGNOSTICS}>,1,0>
    MW2_XEX_SHA256_SP="${xex_hash_SP}" MW2_XEX_SHA256_MP="${xex_hash_MP}"
    MW2_DISC_SHA256_SP="${xex_hash_SP}" MW2_DISC_SHA256_MP="${xex_hash_MP}"
    $<$<BOOL:${AW_NX_CLOCKS_TURN}>:MW2_CLOCKS_TURN_TOOL=1>
    $<$<BOOL:${NINTENDO_SWITCH2}>:MW2_SWITCH2=1>)
set(SIMDE_DIR "${ROOT}/XenonRecomp/thirdparty/simde")
if(NOT EXISTS "${SIMDE_DIR}/simde/simde-common.h" AND EXISTS "${ROOT}/third_party/simde/simde/simde-common.h")
    set(SIMDE_DIR "${ROOT}/third_party/simde")
endif()
set(VULKAN_INCLUDE "${AW_NX_MESA_SDK}/include")
if(NOT EXISTS "${VULKAN_INCLUDE}/vulkan/vulkan.h")
    set(VULKAN_INCLUDE "${AW_NX_MESA_SOURCE}/include")
endif()
target_include_directories(aw_nx PRIVATE
    "${ROOT}/runtime"
    "${ROOT}/third_party/stb"
    "${PPC_DIR}"
    "${SIMDE_DIR}" "${SIMDE_DIR}/simde"
    "${CMAKE_BINARY_DIR}/generated"
    "${VULKAN_INCLUDE}")
if(AW_NX_TITLE STREQUAL "awmp17")
    target_compile_definitions(aw_nx PRIVATE MW2_HAVE_XEX_PATCHER=1)
    target_include_directories(aw_nx PRIVATE
        "${XENON}/XenonUtils"
        "${XENON}/thirdparty/libmspack/libmspack/mspack"
        "${XENON}/thirdparty/tiny-AES-c"
        "${XENON}/thirdparty/TinySHA1")
endif()
target_compile_options(aw_nx PRIVATE -fwrapv
    # The crash report walks the frame-pointer chain (runtime/switch/crash_switch.cpp).
    -fno-omit-frame-pointer
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-psabi -Wno-attributes>)

# ---- how the runtime is compiled ---------------------------------------------
# The runtime, the renderer and the XMA decoder are devkitA64's GCC at
# `-g -O2 -fno-omit-frame-pointer`, file by file, no profile. The frame
# pointer stays: the crash report's backtrace walks the chain of frame records
# (runtime/switch/crash_switch.cpp, aw_nx_report_exit), and so does the
# profile's call stacks (tools/switch_profile.py); -g costs nothing in the
# code. Three build options, all off, each a build of its own to compare on a
# console (docs/building.md, "How the runtime is compiled"):
#
#   AW_NX_RUNTIME_O3=ON    -O3 for the files the console's profile of a match
#                          (SwitchPerf2's pq1: six bots on Retreat) puts its
#                          time in: the renderer and what feeds it, the
#                          kernel's waits, the sound, and the XMA decoder's
#                          hot files (third_party/ffmpeg-xenia).
#   AW_NX_RUNTIME_LTO=ON   link-time optimisation across the runtime and the
#                          decoder (not the recompiled code: that is clang's
#                          static library, and not NVK's). AW_NX_LTO_JOBS
#                          bounds the link's parallel partitions, and with it
#                          the memory it takes.
#   AW_NX_RUNTIME_PGO=generate|use   GCC's profile-guided optimisation of the
#                          O3 files' list. `generate` builds the training
#                          program: its counters are written to
#                          sdmc:/aw-nx/pgo when the process ends through
#                          exit(); copy the folder to the PC and build with
#                          AW_NX_RUNTIME_PGO=use AW_NX_PGO_DIR=<the folder>.
#                          The training run itself is a console's.
#
# Each option's default can be set from an environment variable of the same
# name, for switch/build.sh, which configures only once.
foreach(option AW_NX_RUNTIME_O3 AW_NX_RUNTIME_LTO)
    set(default OFF)
    if(DEFINED ENV{${option}})
        set(default "$ENV{${option}}")
    endif()
    option(${option} "see switch/CMakeLists.txt, 'how the runtime is compiled'" ${default})
endforeach()
set(AW_NX_LTO_JOBS "$ENV{AW_NX_LTO_JOBS}" CACHE STRING "Partitions the LTO link works on at once (default 4)")
if(NOT AW_NX_LTO_JOBS)
    set(AW_NX_LTO_JOBS 4)
endif()
set(AW_NX_RUNTIME_PGO "$ENV{AW_NX_RUNTIME_PGO}" CACHE STRING "generate, use or empty: GCC profile-guided optimisation of the hot files")
set(AW_NX_PGO_DIR "$ENV{AW_NX_PGO_DIR}" CACHE PATH "AW_NX_RUNTIME_PGO=use: the folder the training run's .gcda files were copied to")
if(AW_NX_RUNTIME_PGO AND NOT AW_NX_RUNTIME_PGO MATCHES "^(generate|use)$")
    message(FATAL_ERROR "AW_NX_RUNTIME_PGO must be generate, use or empty, not '${AW_NX_RUNTIME_PGO}'")
endif()
if(AW_NX_RUNTIME_PGO STREQUAL "use" AND NOT IS_DIRECTORY "${AW_NX_PGO_DIR}")
    message(FATAL_ERROR "AW_NX_RUNTIME_PGO=use needs AW_NX_PGO_DIR, the folder of the training run's .gcda files")
endif()

# The profile's hot files, by the functions it names: DrawInSlot, TexturesFor
# and the draw record (renderer_draw), the constant tables and the vector
# copies under them (renderer_arena, texture_cache), the memory watch's
# lookups (memory_watch), the register writes (command_processor), the
# recorder's loop, kernel::Wait and the dispatcher's lock (objects, sync*),
# the sound's mixer side (apu, kernel/audio, audio_switch).
set(AW_NX_HOT_SOURCES
    gpu/vulkan/renderer_draw.cpp gpu/vulkan/renderer_arena.cpp gpu/vulkan/renderer_resolve.cpp
    gpu/vulkan/renderer_frame.cpp gpu/vulkan/renderer_pipelines.cpp gpu/vulkan/texture_cache.cpp
    gpu/vulkan/recorder.cpp
    gpu/command_processor.cpp gpu/memory_watch.cpp gpu/texture.cpp gpu/arena.cpp
    kernel/objects.cpp kernel/sync_objects.cpp kernel/sync.cpp
    apu/xma.cpp apu/audio.cpp kernel/audio.cpp switch/audio_switch.cpp)
set(AW_NX_PGO_FLAGS "")
if(AW_NX_RUNTIME_PGO STREQUAL "generate")
    # No value profiling: devkitA64's libgcov keeps the indirect-call
    # profiler's variables thread-local through tpidr_el0, which Horizon's
    # threads do not set (libnx keeps its thread data elsewhere), and a
    # profiler that touches them faults. The counters are then plain
    # globals, not updated atomically (-fprofile-correction at `use` allows
    # for the races); only indirect-call promotion is lost. The prefix path
    # keeps the profile's names to the object's path in the build folder, so
    # the training build and the final one look for the same files. The names
    # are the object's path under the build folder with '#' for '/': that path
    # holds the source's whole path (CMake mirrors a source outside the build
    # folder), so the final build must be of the same checkout, at the same
    # path, as the training build.
    set(AW_NX_PGO_FLAGS -fprofile-generate=sdmc:/aw-nx/pgo -fno-profile-values -fprofile-update=single
        "-fprofile-prefix-path=${CMAKE_BINARY_DIR}")
elseif(AW_NX_RUNTIME_PGO STREQUAL "use")
    # A file the training run never reached has no profile and builds as
    # without one: -Wno-missing-profile is what lets that pass quietly, so
    # the names are looked for here, where a folder of another checkout's
    # files (or none) would otherwise build everything without a profile.
    file(GLOB found_profiles "${AW_NX_PGO_DIR}/*.gcda")
    if(NOT found_profiles)
        message(FATAL_ERROR "AW_NX_PGO_DIR=${AW_NX_PGO_DIR} has no .gcda file")
    endif()
    set(no_profile "")
    foreach(source ${AW_NX_HOT_SOURCES})
        string(REGEX REPLACE "\\.[A-Za-z]+$" "" stem "${ROOT}/runtime/${source}")
        string(REPLACE "/" "#" name "CMakeFiles/aw_nx.dir${stem}")
        if(NOT EXISTS "${AW_NX_PGO_DIR}/${name}.gcda")
            list(APPEND no_profile "${source}")
        endif()
    endforeach()
    if(no_profile)
        message(WARNING "AW_NX_PGO_DIR has no profile of ${no_profile}: they build without one "
                        "(the training build was of another checkout, or its run never reached them)")
    endif()
    set(AW_NX_PGO_FLAGS "-fprofile-use=${AW_NX_PGO_DIR}" "-fprofile-prefix-path=${CMAKE_BINARY_DIR}"
        -fprofile-partial-training -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch)
endif()
foreach(source ${AW_NX_HOT_SOURCES})
    if(AW_NX_RUNTIME_O3)
        set_property(SOURCE "${ROOT}/runtime/${source}" APPEND PROPERTY COMPILE_OPTIONS -O3)
    endif()
    if(AW_NX_PGO_FLAGS)
        set_property(SOURCE "${ROOT}/runtime/${source}" APPEND PROPERTY COMPILE_OPTIONS ${AW_NX_PGO_FLAGS})
    endif()
endforeach()
if(AW_NX_RUNTIME_LTO)
    # IR only in the objects (gcc-ar, the archiver the toolchain file picks,
    # indexes them), so a build with it costs no more to compile than without.
    target_compile_options(aw_nx PRIVATE -flto -fno-fat-lto-objects)
endif()
message(STATUS "runtime flags: O3=${AW_NX_RUNTIME_O3} LTO=${AW_NX_RUNTIME_LTO} PGO='${AW_NX_RUNTIME_PGO}'")

# ---- the XMA decoder ---------------------------------------------------------
add_subdirectory("${ROOT}/third_party/ffmpeg-xenia" ffmpeg-xenia)
target_link_libraries(aw_nx PRIVATE ffmpeg_xma)

# ---- linking -----------------------------------------------------------------
if(NOT EXISTS "${AW_NX_PPC_LIBRARY}")
    message(WARNING "${AW_NX_PPC_LIBRARY} is missing -- switch/build_ppc.sh makes it; the link will fail until then")
endif()
if(NOT EXISTS "${AW_NX_MESA_SDK}/lib/libvulkan.a")
    message(WARNING "${AW_NX_MESA_SDK}/lib/libvulkan.a is missing -- switch/build_mesa.sh makes it")
endif()
if(NINTENDO_SWITCH2)
    set(AW_NX_PLATFORM_LIB "${NX_ROOT}/lib")   # libounce
else()
    set(AW_NX_PLATFORM_LIB "${DEVKITPRO}/libnx/lib")
endif()
target_link_directories(aw_nx PRIVATE
    "${AW_NX_MESA_SDK}/lib"
    "${DEVKITPRO}/portlibs/switch/lib"
    "${AW_NX_PLATFORM_LIB}")
# NVK's archives are listed twice for the rescan, as Mesa's own pkg-config
# does (the link order kyokoxdev/mw2nx uses).
if(NINTENDO_SWITCH2)
    # The Mesa SDK's archive by its path: Switch2.cmake puts the devkit's own
    # portlibs/switch2 ahead of every -L, and its libvulkan.a is OunceVK's.
    set(AW_NX_VULKAN "${AW_NX_MESA_SDK}/lib/libmesa_vulkan.a")
    if(NOT EXISTS "${AW_NX_VULKAN}")
        message(FATAL_ERROR "${AW_NX_VULKAN} is missing: -DAW_NX_MESA_SDK=<the Switch 2 Horizon Mesa SDK's portlibs/switch2>")
    endif()
else()
    set(AW_NX_VULKAN vulkan)
endif()
target_link_libraries(aw_nx PRIVATE
    "${AW_NX_PPC_LIBRARY}"
    "${AW_NX_VULKAN}" expat zstd z nx
    "${AW_NX_VULKAN}" expat zstd z nx
    stdc++ m)
target_link_options(aw_nx PRIVATE -pthread
    "LINKER:--gc-sections"
    # Every thread libnx makes goes through runtime/switch/platform_switch.cpp,
    # for a priority and a stack the runtime's threads can live with.
    "LINKER:--wrap=threadCreate"
    "LINKER:--wrap=diagAbortWithResult"
    "LINKER:--wrap=svcBreak"
    "LINKER:--wrap=svcExitProcess"
    "LINKER:-Map=${CMAKE_BINARY_DIR}/${AW_NX_TITLE}.map")
set_property(TARGET aw_nx APPEND PROPERTY LINK_DEPENDS "${AW_NX_PPC_LIBRARY}")
if(NOT NINTENDO_SWITCH2)
    # Why NVK lost a channel, and the device memory it holds, into the log
    # (runtime/switch/nvk_log_switch.cpp).
    target_link_options(aw_nx PRIVATE "LINKER:--wrap=nouveau_horizon_log"
        "LINKER:--wrap=nouveau_horizon_device_mark_lost"
        "LINKER:--wrap=nouveau_horizon_va_bind" "LINKER:--wrap=nouveau_horizon_va_unbind"
        "LINKER:--wrap=nouveau_horizon_va_put"
        "LINKER:--wrap=nouveau_horizon_device_account_alloc"
        "LINKER:--wrap=nouveau_horizon_device_account_free")
    # newlib's malloc, with the large pieces taken out of it and a census of
    # who holds what (runtime/switch/heap_switch.cpp).
    target_link_options(aw_nx PRIVATE "LINKER:--wrap=_malloc_r" "LINKER:--wrap=_free_r"
        "LINKER:--wrap=_realloc_r" "LINKER:--wrap=_calloc_r" "LINKER:--wrap=_memalign_r"
        "LINKER:--wrap=_malloc_usable_size_r")
endif()
if(AW_NX_RUNTIME_LTO)
    target_link_options(aw_nx PRIVATE "-flto=${AW_NX_LTO_JOBS}")
    # A wrapped symbol's definition (__wrap_X) is referenced only by the
    # linker's renaming, which the LTO plugin does not see: named, so that
    # the link keeps each.
    get_target_property(AW_NX_LINK_OPTIONS aw_nx LINK_OPTIONS)
    foreach(option ${AW_NX_LINK_OPTIONS})
        if(option MATCHES "^LINKER:--wrap=(.+)$")
            target_link_options(aw_nx PRIVATE "LINKER:--undefined=__wrap_${CMAKE_MATCH_1}")
        endif()
    endforeach()
endif()
if(AW_NX_RUNTIME_PGO STREQUAL "generate")
    target_link_libraries(aw_nx PRIVATE gcov)
endif()

# ---- the homebrew ------------------------------------------------------------
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/nro_icon.cmake")
aw_nx_nro_icon(NRO_ICON)
if(NINTENDO_SWITCH2)
    set(AW_NX_AUTHOR aw-nx2)
else()
    set(AW_NX_AUTHOR aw-nx)
endif()
nx_generate_nacp(OUTPUT "${CMAKE_BINARY_DIR}/${AW_NX_TITLE}.nacp"
    NAME "${NRO_NAME}" AUTHOR "${AW_NX_AUTHOR}" VERSION "${AW_NX_VERSION}")
nx_create_nro(aw_nx
    OUTPUT "${CMAKE_BINARY_DIR}/${AW_NX_TITLE}.nro"
    NACP "${CMAKE_BINARY_DIR}/${AW_NX_TITLE}.nacp"
    ICON "${NRO_ICON}")
