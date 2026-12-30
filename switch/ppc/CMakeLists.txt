# The recompiled guest code of one title as a static library, built by clang
# for Horizon (switch/cmake/switch-clang.cmake). The top-level CMakeLists.txt
# links it into the Switch executable with -DAW_NX_PPC_LIBRARY=<this .a>.
#
#   cmake -S switch/ppc -B out/switch-ppc-aw -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=switch/cmake/switch-clang.cmake -DAW_NX_TITLE=aw
#
# How it is optimised, each off unless asked (switch/build_ppc.sh: DIRECT=1,
# LTO=1, PGO=generate|use):
#   -DAW_NX_DIRECT_CALLS=ON   a call of a function nothing hooks goes to the
#                             function itself, so it may be inlined
#   -DAW_NX_LTO=ON            and across the generated files (ThinLTO)
#   -DAW_NX_LOCAL_REGISTERS=ON  the argument registers no other function reads
#                             are locals (needs direct calls)
#   -DAW_NX_PGO=generate      a library that counts what runs, for a console
#   -DAW_NX_PGO=use           optimised with what a console counted
# And one thing on unless asked otherwise (FP_EXACT=0):
#   -DAW_NX_FP_EXACT=OFF      the negated multiply-adds as the recompiler
#                             wrote them: the build before 5 December 2026
# And one off unless asked (FP_AS_WRITTEN=1):
#   -DAW_NX_FP_AS_WRITTEN=ON  -frounding-math: each floating-point operation
#                             compiled where and as it is written
cmake_minimum_required(VERSION 3.20)
project(aw_nx_ppc C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The commands the files are compiled with, for switch/pgo/pgo_check.py.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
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

# ---- the generated code as the Switch compiles it -----------------------------
# tools/direct_calls.py writes a copy of the generated files into this build
# folder, the tree itself unchanged, with what the two options below ask for.
# The copies are made again when the tree, the tool or (for direct calls) one
# of the runtime's sources changes, and only those that came out different are
# compiled again.
#
# Direct calls. Every function of the title is called by a weak alias, which
# is how the runtime's hooks take a function's place, and which no compiler
# inlines: another definition may come. In the copies the functions the
# runtime does not name are called by their own name and their alias is a
# strong one (95 to 97% of a title's calls: fewer the more functions the
# runtime names). What keeps a hook reached is in the tool's notes: a hook
# of a function called directly does not link, and a build's check reads the
# library's calls, none of which may go past a weak name.
option(AW_NX_DIRECT_CALLS "Calls between the recompiled functions nothing hooks are direct, so they may be inlined" OFF)
# Local registers. The recompiler keeps r3 to r10, f0 to f13 and v0 to v13 in
# the context every function is given, and most uses of them are scratch that
# no other function reads, stored and loaded all the same. In the copies those
# are locals; which they are is read out of the whole title's code
# (tools/local_registers.py says how, and what it assumes).
option(AW_NX_LOCAL_REGISTERS "The argument registers no other function reads are locals (needs AW_NX_DIRECT_CALLS)" OFF)
if(AW_NX_LOCAL_REGISTERS AND NOT AW_NX_DIRECT_CALLS)
    message(FATAL_ERROR "AW_NX_LOCAL_REGISTERS needs AW_NX_DIRECT_CALLS")
endif()
# The negated multiply-adds as the console computes them. vnmsubfp, fnmsub
# and fnmadd do not negate a NaN result on the PowerPC ("a QNaN result is not
# negated"); the recompiler's form flips the sign whatever the value, and the
# compiler folds that flip into the operations beside it (an add of a negated
# value is a subtraction: the same number for every number, and another NaN)
# in other places from one build to the next: a ThinLTO library and a plain
# one left other bytes for the same input (sub_8229CE78 and sub_8229D3F8 of
# awmp17, given a NaN), and neither left the console's. The copies have those
# instructions with guest_fp.h's two helpers (tools/direct_calls.py
# --fp-exact). OFF is the code as it was built before, for a console to
# compare.
option(AW_NX_FP_EXACT "The negated multiply-adds leave a NaN as the console does" ON)
# Each floating-point operation where and as it is written. The title sets
# the rounding and the flush-to-zero mode as it goes (ctx.fpscr, by an msr),
# and a compiler told nothing assumes they never change: it may move an
# operation across the change, and it rewrites what has the same value for
# every number and another NaN. -frounding-math has clang keep each operation
# as the source has it. Off unless asked: it costs instructions (1 to 4% in
# the two functions measured), and the helper above is what the two cases
# found needed.
option(AW_NX_FP_AS_WRITTEN "The recompiled code's floating-point operations compiled where and as written (-frounding-math)" OFF)
# The bytes of a guest vector turned round (every lvx and stvx) by a shuffle
# the compiler knows, instead of a lookup in a table it must take for a
# variable, and packed normals handled four components at once
# (guest_vector.h; tools/direct_calls.py --vectors).
option(AW_NX_VECTORS "A guest vector's bytes are turned round and its packed normals handled by operations the compiler knows" OFF)
# Single precision. The recompiler works in double and rounds, a conversion
# before and after every operation; where all an operation is given is known to
# be single, the copies have it in single precision, rounded once as the
# console does (tools/single_floats.py).
option(AW_NX_SINGLES "Single-precision operations of the title are ones of the processor" OFF)
if(AW_NX_DIRECT_CALLS OR AW_NX_FP_EXACT OR AW_NX_VECTORS OR AW_NX_SINGLES)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
    set(GENERATED_SOURCES "")
    foreach(source ${PPC_SOURCES})
        get_filename_component(name "${source}" NAME)
        list(APPEND GENERATED_SOURCES "${GENERATED_DIR}/${name}")
    endforeach()
    file(GLOB TREE_SOURCES CONFIGURE_DEPENDS "${PPC_DIR}/*.cpp" "${PPC_DIR}/*.h")
    set(PASS_OPTIONS "")
    set(NAMING_SOURCES "")
    if(AW_NX_DIRECT_CALLS)
        # What the tool reads to know which functions the runtime names.
        set(NAMING_GLOBS "")
        foreach(folder runtime launcher switch)
            foreach(pattern *.c *.cc *.cpp *.cxx *.h *.hh *.hpp *.inc *.inl *.S *.s *.cmake CMakeLists.txt)
                list(APPEND NAMING_GLOBS "${AW_ROOT}/${folder}/${pattern}")
            endforeach()
        endforeach()
        file(GLOB_RECURSE NAMING_SOURCES CONFIGURE_DEPENDS ${NAMING_GLOBS})
    else()
        list(APPEND PASS_OPTIONS --no-direct)
    endif()
    if(AW_NX_FP_EXACT)
        list(APPEND PASS_OPTIONS --fp-exact)
    endif()
    if(AW_NX_LOCAL_REGISTERS)
        list(APPEND PASS_OPTIONS --locals)
    endif()
    if(AW_NX_VECTORS)
        list(APPEND PASS_OPTIONS --vectors)
    endif()
    if(AW_NX_SINGLES)
        list(APPEND PASS_OPTIONS --singles)
    endif()
    add_custom_command(
        OUTPUT ${GENERATED_SOURCES} "${GENERATED_DIR}/direct_calls.txt"
        COMMAND "${Python3_EXECUTABLE}" -B "${AW_ROOT}/tools/direct_calls.py"
                --tree "${PPC_DIR}" --out "${GENERATED_DIR}" --root "${AW_ROOT}" ${PASS_OPTIONS}
        DEPENDS "${AW_ROOT}/tools/direct_calls.py" "${AW_ROOT}/tools/local_registers.py"
                "${AW_ROOT}/tools/single_floats.py" ${TREE_SOURCES} ${NAMING_SOURCES}
        COMMENT "The generated code as the Switch compiles it (tools/direct_calls.py ${PASS_OPTIONS})"
        VERBATIM)
    set(PPC_SOURCES ${GENERATED_SOURCES})
endif()

list(APPEND PPC_SOURCES
    "${PPC_DIR}/ppc_func_mapping.cpp"
    "${PPC_DIR}/ppc_stores_marked.cpp"
    "${PPC_DIR}/ppc_guest_folded.cpp"
    "${AW_ROOT}/runtime/recomp/ppc_extra_instructions.cpp")

set(SIMDE "${AW_ROOT}/XenonRecomp/thirdparty/simde")
# runtime/mmio_hook.h: the stores at an offset from r1 without the watch's mark.
option(AW_NX_SP_UNMARKED "Guest stack stores leave no dirty mark" OFF)
# The recompiled code's settings, on whichever target compiles it.
function(aw_nx_ppc_settings target)
    target_include_directories(${target} PRIVATE "${PPC_DIR}" "${SIMDE}" "${SIMDE}/simde" "${AW_ROOT}/switch/ppc")
    target_compile_definitions(${target} PRIVATE ${TITLE_DEFINITIONS})
    if(AW_NX_SP_UNMARKED)
        target_compile_definitions(${target} PRIVATE AW_NX_SP_UNMARKED=1)
    endif()
    # As the top-level build: machine output, guest arithmetic wraps, and the
    # hardware-register stores go through the XMA hook.
    target_compile_options(${target} PRIVATE -w -fwrapv
        -include "${AW_ROOT}/runtime/mmio_hook.h")
    if(AW_NX_FP_AS_WRITTEN)
        target_compile_options(${target} PRIVATE -frounding-math)
    endif()
endfunction()

# ---- across the files (ThinLTO) ---------------------------------------------
# The generated files are compiled to LLVM bitcode and made one relocatable
# object by lld (-r), which is where a function of one file is inlined into
# its caller in another; the runtime's link, GNU ld's, then takes that object
# as it took the 200. The runtime itself is devkitA64 GCC's and is not in it.
# Nothing is hidden from that link: with -r every symbol stays as it was
# written, a weak alias weak, so a hook replaces a function as before and
# LLVM, which never inlines through a weak symbol, has nothing of a hooked
# function in its callers. AW_NX_LTO_JOBS modules are optimised at a time
# (awmp17, 6 at a time: lld's two minutes, 0.8 GB at its peak; 1.3 GB in the
# counting build).
# What it may change besides speed is the sign of a NaN an operation makes,
# which LLVM leaves open and inlining decides otherwise. Of 1,248 runs of 430
# of awmp17's functions on made-up inputs (5 December 2026), 1,246 left the
# same bytes in the plain, direct, ThinLTO and profiled libraries; in two
# (sub_8229CE78, sub_8229D3F8) the ThinLTO libraries left NaNs of the other
# sign, and FFFFFFFF where the plain one left 7F7F7F7F. That was the negated
# multiply-adds, which AW_NX_FP_EXACT above now writes as the console
# computes them.
option(AW_NX_LTO "Optimise the recompiled code across its files (ThinLTO; needs lld)" OFF)
set(AW_NX_LTO_JOBS 2 CACHE STRING "How many modules ThinLTO optimises at a time")

# ---- with a profile -----------------------------------------------------------
# generate: the library counts how often each branch of the recompiled code
# runs (clang's IR instrumentation) and switch/pgo/counters.cpp, the counters'
# runtime for Horizon, writes them to the SD card as the game goes
# (sdmc:/aw-nx/pgo/<title>_<n>.profraw). use: the code is laid out, inlined
# and split by AW_NX_PGO_PROFILE, what llvm-profdata merged of those files
# (switch/pgo/pgo_check.py). A profile belongs to the tree, the compiler and
# the options it was counted with: a function whose shape changed since is
# compiled without its counts, and nothing else is lost.
set(AW_NX_PGO "" CACHE STRING "Profile-guided optimisation of the recompiled code: generate, use or empty")
set_property(CACHE AW_NX_PGO PROPERTY STRINGS "" generate use)
set(AW_NX_PGO_PROFILE "${AW_ROOT}/switch/pgo/${AW_NX_TITLE}.profdata" CACHE FILEPATH
    "AW_NX_PGO=use: the merged profile (llvm-profdata merge of the console's .profraw files)")
set(PGO_OPTIONS "")
if(AW_NX_PGO STREQUAL "generate")
    if(NOT CMAKE_CXX_COMPILER_VERSION MATCHES "^18\\.")
        message(FATAL_ERROR "AW_NX_PGO=generate: switch/pgo/counters.cpp writes LLVM 18's profile (raw version 9), "
                            "and this clang is ${CMAKE_CXX_COMPILER_VERSION}")
    endif()
    if(NOT EXISTS "${AW_NX_CLANG_RESOURCE}/include/profile/InstrProfData.inc")
        message(FATAL_ERROR "AW_NX_PGO=generate: ${AW_NX_CLANG_RESOURCE}/include/profile/InstrProfData.inc is "
                            "missing (Ubuntu: libclang-rt-18-dev)")
    endif()
    # The title's calls of this import go through the counters' runtime, which
    # starts its writer at the first of them: by then the runtime is up.
    file(STRINGS "${PPC_DIR}/ppc_recomp_shared.h" enter REGEX "^PPC_FUNC\\(__imp__RtlEnterCriticalSection\\);")
    if(NOT enter)
        message(FATAL_ERROR "AW_NX_PGO=generate: ${PPC_DIR} does not import RtlEnterCriticalSection")
    endif()
    # No value profiling: its runtime allocates and is not written for Horizon.
    set(PGO_OPTIONS -fprofile-generate "SHELL:-mllvm -disable-vp"
        -D__imp__RtlEnterCriticalSection=mw2_pgo_RtlEnterCriticalSection)
elseif(AW_NX_PGO STREQUAL "use")
    if(NOT EXISTS "${AW_NX_PGO_PROFILE}")
        message(FATAL_ERROR "AW_NX_PGO=use: no profile at ${AW_NX_PGO_PROFILE} (switch/pgo/pgo_check.py --merge)")
    endif()
    # A function changed since the counting is compiled without its counts.
    set(PGO_OPTIONS "-fprofile-use=${AW_NX_PGO_PROFILE}"
        -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date)
    message(STATUS "Profile: ${AW_NX_PGO_PROFILE}")
elseif(AW_NX_PGO)
    message(FATAL_ERROR "AW_NX_PGO must be generate, use or empty, not '${AW_NX_PGO}'")
endif()

if(AW_NX_LTO)
    if(NOT AW_NX_LLD)
        message(FATAL_ERROR "AW_NX_LTO needs lld (${AW_NX_LLD_NAME}): Ubuntu's lld-${AW_NX_CLANG_VERSION}, or an LLVM "
                            "release's bin folder as -DAW_NX_LLVM_DIR")
    endif()
    add_library(ppc_bitcode OBJECT ${PPC_SOURCES})
    aw_nx_ppc_settings(ppc_bitcode)
    target_compile_options(ppc_bitcode PRIVATE -flto=thin ${PGO_OPTIONS})
    set(LTO_OBJECT "${CMAKE_BINARY_DIR}/ppc_${AW_NX_TITLE}.lto.o")
    # The 200 objects through a file: more than a Windows command line takes.
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/ppc_bitcode.rsp"
         CONTENT "\"$<JOIN:$<TARGET_OBJECTS:ppc_bitcode>,\"\n\">\"\n")
    add_custom_command(
        OUTPUT "${LTO_OBJECT}"
        COMMAND "${AW_NX_LLD}" -r --lto-O3 "--thinlto-jobs=${AW_NX_LTO_JOBS}"
                "--thinlto-cache-dir=${CMAKE_BINARY_DIR}/lto-cache"
                -o "${LTO_OBJECT}" "@${CMAKE_BINARY_DIR}/ppc_bitcode.rsp"
        DEPENDS $<TARGET_OBJECTS:ppc_bitcode> "${CMAKE_BINARY_DIR}/ppc_bitcode.rsp"
        COMMENT "ThinLTO of the recompiled code, ${AW_NX_LTO_JOBS} modules at a time"
        VERBATIM)
    set_source_files_properties("${LTO_OBJECT}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_library(ppc_recomp STATIC "${LTO_OBJECT}")
    set_target_properties(ppc_recomp PROPERTIES LINKER_LANGUAGE CXX)
    set(PPC_CODE ppc_bitcode)
else()
    add_library(ppc_recomp STATIC ${PPC_SOURCES})
    aw_nx_ppc_settings(ppc_recomp)
    target_compile_options(ppc_recomp PRIVATE ${PGO_OPTIONS})
    set(PPC_CODE ppc_recomp)
endif()
set_target_properties(ppc_recomp PROPERTIES OUTPUT_NAME "ppc_${AW_NX_TITLE}")
if(AW_NX_PGO STREQUAL "use")
    # Ninja does not know what -fprofile-use reads: a new profile compiles everything again.
    set_source_files_properties(${PPC_SOURCES} PROPERTIES OBJECT_DEPENDS "${AW_NX_PGO_PROFILE}")
endif()
if(AW_NX_PGO STREQUAL "generate")
    # The counters' runtime, neither counted itself nor part of the ThinLTO.
    add_library(ppc_counters OBJECT "${AW_ROOT}/switch/pgo/counters.cpp")
    target_include_directories(ppc_counters PRIVATE "${AW_ROOT}/runtime")
    target_compile_definitions(ppc_counters PRIVATE MW2_PGO_TITLE="${AW_NX_TITLE}")
    target_compile_options(ppc_counters PRIVATE -Wall -Wextra)
    target_sources(ppc_recomp PRIVATE $<TARGET_OBJECTS:ppc_counters>)
endif()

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
