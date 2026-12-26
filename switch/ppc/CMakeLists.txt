# The recompiled guest code of one title as a static library, built by clang
# for Horizon (switch/cmake/switch-clang.cmake). The top-level CMakeLists.txt
# links it into the Switch executable with -DAW_NX_PPC_LIBRARY=<this .a>.
#
#   cmake -S switch/ppc -B out/switch-ppc-aw -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=switch/cmake/switch-clang.cmake -DAW_NX_TITLE=aw
cmake_minimum_required(VERSION 3.20)
project(aw_nx_ppc C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

get_filename_component(AW_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(AW_NX_TITLE "aw" CACHE STRING "aw (campaign), awmp (multiplayer) or awmp17 (multiplayer with title update 17)")
if(AW_NX_TITLE STREQUAL "aw")
    set(PPC_DIR "${AW_ROOT}/ppc_aw")
    set(TITLE_DEFINITIONS MW3_TITLE=1 AW_TITLE=1)
elseif(AW_NX_TITLE STREQUAL "awmp")
    set(PPC_DIR "${AW_ROOT}/ppc_aw_mp")
    set(TITLE_DEFINITIONS MW3_TITLE=1 AW_TITLE=1 AW_TITLE_MP=1)
elseif(AW_NX_TITLE STREQUAL "awmp17")
    set(PPC_DIR "${AW_ROOT}/ppc_aw_mp_tu17")
    set(TITLE_DEFINITIONS MW3_TITLE=1 AW_TITLE=1 AW_TITLE_MP=1 AW_TITLE_TU17=1)
else()
    message(FATAL_ERROR "AW_NX_TITLE must be aw, awmp or awmp17")
endif()

file(GLOB PPC_SOURCES CONFIGURE_DEPENDS "${PPC_DIR}/ppc_recomp.*.cpp")
if(NOT PPC_SOURCES)
    message(FATAL_ERROR "${PPC_DIR} is empty -- run switch/recomp.sh first")
endif()
# The stores keep the memory watch on the Switch (runtime/mmio_hook.h).
if(NOT EXISTS "${PPC_DIR}/ppc_stores_marked.cpp")
    message(FATAL_ERROR "${PPC_DIR}'s stores are not marked -- run switch/mark_stores.sh ${PPC_DIR}")
endif()
# And their addresses fold the second window of the bank on the Switch 2.
if(NOT EXISTS "${PPC_DIR}/ppc_guest_folded.cpp")
    message(FATAL_ERROR "${PPC_DIR}'s addresses are not marked -- run switch/mark_stores.sh ${PPC_DIR}")
endif()
list(APPEND PPC_SOURCES
    "${PPC_DIR}/ppc_func_mapping.cpp"
    "${PPC_DIR}/ppc_stores_marked.cpp"
    "${PPC_DIR}/ppc_guest_folded.cpp"
    "${AW_ROOT}/runtime/recomp/ppc_extra_instructions.cpp")

set(SIMDE "${AW_ROOT}/XenonRecomp/thirdparty/simde")
add_library(ppc_recomp STATIC ${PPC_SOURCES})
target_include_directories(ppc_recomp PRIVATE "${PPC_DIR}" "${SIMDE}" "${SIMDE}/simde")
target_compile_definitions(ppc_recomp PRIVATE ${TITLE_DEFINITIONS})
# runtime/mmio_hook.h: the stores at an offset from r1 without the watch's mark.
option(AW_NX_SP_UNMARKED "Guest stack stores leave no dirty mark" OFF)
if(AW_NX_SP_UNMARKED)
    target_compile_definitions(ppc_recomp PRIVATE AW_NX_SP_UNMARKED=1)
endif()
# As the top-level build: machine output, guest arithmetic wraps, and the
# hardware-register stores go through the XMA hook.
target_compile_options(ppc_recomp PRIVATE -w -fwrapv
    -include "${AW_ROOT}/runtime/mmio_hook.h")
set_target_properties(ppc_recomp PROPERTIES OUTPUT_NAME "ppc_${AW_NX_TITLE}")

# awmp17 makes its executable from the disc's and the title update's patch at
# every start (runtime/install/install.cpp), with XenonRecomp's patcher. It is
# clang's to compile too: XenonUtils/xbox.h has big-endian members, which have
# constructors, in anonymous structs, and GCC refuses those. The objects go
# into this library, which the runtime is linked with.
if(AW_NX_TITLE STREQUAL "awmp17")
    set(XENON "${AW_ROOT}/XenonRecomp")
    if(NOT EXISTS "${XENON}/XenonUtils/xex_patcher.cpp")
        message(FATAL_ERROR "awmp17 needs XenonRecomp/ for its patcher -- run switch/recomp.sh first")
    endif()
    add_library(xex_patcher OBJECT
        "${AW_ROOT}/runtime/install/xex_patcher_moves.cpp"
        "${XENON}/XenonUtils/memory_mapped_file.cpp"
        "${XENON}/thirdparty/libmspack/libmspack/mspack/lzxd.c"
        "${XENON}/thirdparty/tiny-AES-c/aes.c")
    # Horizon has no <sys/mman.h>: compat/ has one (runtime/switch/mman_switch.cpp).
    target_include_directories(xex_patcher PRIVATE
        "${AW_ROOT}/runtime/switch/compat"
        "${XENON}/XenonUtils"
        "${XENON}/thirdparty/libmspack/libmspack/mspack"
        "${XENON}/thirdparty/tiny-AES-c"
        "${XENON}/thirdparty/TinySHA1"
        "${SIMDE}" "${SIMDE}/simde")
    target_compile_definitions(xex_patcher PRIVATE MW2_HAVE_XEX_PATCHER=1)
    target_compile_options(xex_patcher PRIVATE -w)
    target_sources(ppc_recomp PRIVATE $<TARGET_OBJECTS:xex_patcher>)
endif()
