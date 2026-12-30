# clang targeting Horizon (aarch64-none-elf) with devkitA64's newlib and
# libstdc++ headers. Used only for the recompiled guest code (switch/ppc/),
# which uses clang builtins and has no thread-local storage; the runtime,
# which does, is built by devkitA64 GCC (switch/cmake/switch-devkitA64.cmake),
# whose -mtp=soft is how libnx provides TLS.
#
# -DAW_NX_SWITCH2=ON builds for the Nintendo Switch 2 (libounce's headers, its
# Cortex-A78C cores). -DAW_NX_LLVM_DIR=<folder> takes clang from an LLVM
# release's bin folder instead of clang-<version> on the PATH: under Windows,
# switch/windows/build.ps1 gives it one (clang.exe, llvm-ar.exe). lld, from
# the same place, is only what -DAW_NX_LTO=ON asks for (switch/ppc): it makes
# one object of the recompiled code's bitcode, and links nothing else.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# What the compiler checks' own configurations are to be given as well.
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES AW_NX_LLVM_DIR AW_NX_SWITCH2 AW_NX_CLANG_VERSION)

if(NOT DEFINED ENV{DEVKITPRO})
    set(DEVKITPRO /opt/devkitpro)
else()
    set(DEVKITPRO $ENV{DEVKITPRO})
endif()
file(TO_CMAKE_PATH "${DEVKITPRO}" DEVKITPRO)
set(DKA "${DEVKITPRO}/devkitA64")
set(AW_NX_CLANG_VERSION 18 CACHE STRING "clang major version")
set(AW_NX_LLVM_DIR "" CACHE PATH "An LLVM release's bin folder (clang, llvm-ar); empty for clang-<version> on the PATH")
option(AW_NX_SWITCH2 "Build for the Nintendo Switch 2 (libounce)" OFF)

if(AW_NX_LLVM_DIR)
    file(TO_CMAKE_PATH "${AW_NX_LLVM_DIR}" AW_NX_LLVM_DIR)
    set(AW_NX_EXE "")
    if(CMAKE_HOST_WIN32)
        set(AW_NX_EXE ".exe")
    endif()
    set(AW_NX_CLANG "${AW_NX_LLVM_DIR}/clang${AW_NX_EXE}")
    set(CMAKE_C_COMPILER   "${AW_NX_CLANG}")
    set(CMAKE_CXX_COMPILER "${AW_NX_LLVM_DIR}/clang++${AW_NX_EXE}")
    set(CMAKE_AR           "${AW_NX_LLVM_DIR}/llvm-ar${AW_NX_EXE}" CACHE FILEPATH "")
    set(CMAKE_RANLIB       "${AW_NX_LLVM_DIR}/llvm-ranlib${AW_NX_EXE}" CACHE FILEPATH "")
    set(AW_NX_LLD_NAME     "${AW_NX_LLVM_DIR}/ld.lld${AW_NX_EXE}")
    find_program(AW_NX_LLD NAMES ld.lld PATHS "${AW_NX_LLVM_DIR}" NO_DEFAULT_PATH)
else()
    set(AW_NX_CLANG clang-${AW_NX_CLANG_VERSION})
    set(CMAKE_C_COMPILER   clang-${AW_NX_CLANG_VERSION})
    set(CMAKE_CXX_COMPILER clang++-${AW_NX_CLANG_VERSION})
    set(CMAKE_AR           llvm-ar-${AW_NX_CLANG_VERSION} CACHE FILEPATH "")
    set(CMAKE_RANLIB       llvm-ranlib-${AW_NX_CLANG_VERSION} CACHE FILEPATH "")
    set(AW_NX_LLD_NAME     ld.lld-${AW_NX_CLANG_VERSION})
    find_program(AW_NX_LLD NAMES "${AW_NX_LLD_NAME}")
endif()
set(CMAKE_C_COMPILER_TARGET   aarch64-none-elf)
set(CMAKE_CXX_COMPILER_TARGET aarch64-none-elf)

execute_process(COMMAND "${AW_NX_CLANG}" -print-resource-dir
                OUTPUT_VARIABLE AW_NX_CLANG_RESOURCE OUTPUT_STRIP_TRAILING_WHITESPACE)
file(TO_CMAKE_PATH "${AW_NX_CLANG_RESOURCE}" AW_NX_CLANG_RESOURCE)
file(GLOB AW_NX_GCC_VERSIONS LIST_DIRECTORIES true "${DKA}/aarch64-none-elf/include/c++/*")
list(GET AW_NX_GCC_VERSIONS 0 AW_NX_LIBSTDCXX)

if(AW_NX_SWITCH2)
    set(AW_NX_ARCH "-mcpu=cortex-a78c+crypto -fPIE -ffunction-sections -fdata-sections -fno-addrsig -D__SWITCH__ -D__SWITCH2__")
    set(AW_NX_PLATFORM_INCLUDE "${DEVKITPRO}/libounce/include")
else()
    set(AW_NX_ARCH "-mcpu=cortex-a57+crc+crypto -fPIE -ffunction-sections -fdata-sections -fno-addrsig -D__SWITCH__")
    set(AW_NX_PLATFORM_INCLUDE "${DEVKITPRO}/libnx/include")
endif()
set(AW_NX_INCLUDES "-nostdinc -nostdinc++ -isystem ${AW_NX_CLANG_RESOURCE}/include -isystem ${AW_NX_LIBSTDCXX} -isystem ${AW_NX_LIBSTDCXX}/aarch64-none-elf -isystem ${DKA}/aarch64-none-elf/include -isystem ${AW_NX_PLATFORM_INCLUDE}")
set(CMAKE_C_FLAGS_INIT   "${AW_NX_ARCH} ${AW_NX_INCLUDES}")
set(CMAKE_CXX_FLAGS_INIT "${AW_NX_ARCH} ${AW_NX_INCLUDES}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
