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
# The same option as switch/ppc's: here it builds the check that no guest stack
# is in the watched memory (runtime/kernel/guest_stack.h).
option(AW_NX_SP_UNMARKED "Guest stack stores leave no dirty mark" OFF)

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
# Its sums are to come out as the title's own code's do, each step rounded.
set_source_files_properties("${ROOT}/runtime/box_tree_cull.cpp" PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")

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
    $<$<BOOL:${NINTENDO_SWITCH2}>:MW2_SWITCH2=1>)
if(AW_NX_SP_UNMARKED)
    target_compile_definitions(aw_nx PRIVATE AW_NX_SP_UNMARKED=1)
endif()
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

# ---- the recorded profile ----------------------------------------------------
# GCC's profile-guided optimisation of the runtime (docs/building.md, "The
# runtime's profile"). The recompiled code, NVK and the XMA decoder are not in it.
#   use        built with the counts in switch/pgo, recorded on a console
#   generate   the training program: counters in every runtime source, written
#              to sdmc:/aw-nx/pgo (runtime/pgo/training_switch.cpp)
#   off        neither; the Switch 2's default, where it was never measured
set(PGO_DEFAULT "use")
if(NINTENDO_SWITCH2)
    set(PGO_DEFAULT "off")
endif()
set(AW_NX_PGO "${PGO_DEFAULT}" CACHE STRING "The runtime's recorded profile: use, generate or off")
set(PGO_PROFILE "${CMAKE_CURRENT_SOURCE_DIR}/pgo/mp.json.xz")
if(AW_NX_TITLE STREQUAL "aw")
    set(PGO_PROFILE "${CMAKE_CURRENT_SOURCE_DIR}/pgo/sp.json.xz")
endif()
if(AW_NX_PGO STREQUAL "generate")
    # No value profiling: libgcov's indirect-call profiler keeps its state in
    # tpidr_el0, which Horizon's threads do not set. Counters are plain adds,
    # so threads lose some of each other's: -fprofile-correction below. The
    # .gcno files name the functions for tools/switch_pgo.py.
    set(PGO_FLAGS -fprofile-generate=sdmc:/aw-nx/pgo -ftest-coverage -fno-profile-values
        -fprofile-update=single)
    target_sources(aw_nx PRIVATE "${ROOT}/runtime/pgo/training_switch.cpp")
    target_compile_definitions(aw_nx PRIVATE AW_NX_PGO_TRAINING=1)
    target_link_libraries(aw_nx PRIVATE gcov)
elseif(AW_NX_PGO STREQUAL "use")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(PGO_DIR "${CMAKE_BINARY_DIR}/pgo")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${ROOT}/tools/switch_pgo.py" unpack
        "${PGO_PROFILE}" "${PGO_DIR}" --gcc "${CMAKE_CXX_COMPILER_VERSION}" COMMAND_ERROR_IS_FATAL ANY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PGO_PROFILE}" "${ROOT}/tools/switch_pgo.py")
    # Partial training: code the recording never reached is optimised as
    # without a profile, not for size. A function changed since the recording
    # no longer fits its counts and is built without them, silently.
    set(PGO_FLAGS "-fprofile-use=${PGO_DIR}" -fprofile-partial-training -fprofile-correction
        -Wno-missing-profile -Wno-coverage-mismatch)
elseif(NOT AW_NX_PGO STREQUAL "off")
    message(FATAL_ERROR "AW_NX_PGO must be use, generate or off, not '${AW_NX_PGO}'")
endif()
if(PGO_FLAGS)
    list(APPEND PGO_FLAGS "-fprofile-prefix-path=${CMAKE_BINARY_DIR}")
    set(PGO_SOURCES ${RUNTIME_SOURCES})
    # The crash report runs where little may be touched; the stubs are generated.
    list(REMOVE_ITEM PGO_SOURCES "${ROOT}/runtime/switch/crash_switch.cpp" "${PPC_DIR}/stubs_generated.cpp")
    list(FILTER PGO_SOURCES EXCLUDE REGEX "\\.S$")
    set_property(SOURCE ${PGO_SOURCES} APPEND PROPERTY COMPILE_OPTIONS ${PGO_FLAGS})
    foreach(source ${PGO_SOURCES})     # a new profile builds its sources again
        string(REGEX REPLACE "\\.[a-z]+$" "" unit "CMakeFiles/aw_nx.dir${source}")
        string(REPLACE "/" "#" unit "${unit}")
        if(AW_NX_PGO STREQUAL "use" AND EXISTS "${PGO_DIR}/${unit}.gcda")
            set_property(SOURCE "${source}" APPEND PROPERTY OBJECT_DEPENDS "${PGO_DIR}/${unit}.gcda")
        endif()
    endforeach()
endif()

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
