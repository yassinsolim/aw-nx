# The launcher: the one homebrew menu entry, which starts the campaign or
# multiplayer (sdmc:/aw-nx/bin/*.nro) with the player's settings.
#
#   cmake -S switch/launcher -B out/switch-launcher -G Ninja \
#         -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
#   ninja -C out/switch-launcher        # out/switch-launcher/aw-nx.nro
cmake_minimum_required(VERSION 3.20)
project(aw_nx_launcher C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION" AW_NX_VERSION LIMIT_COUNT 1)
# Not cached, and a change to the file configures again: a build folder kept
# from an earlier release takes the new version with the update.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION")

add_executable(launcher main.cpp content.cpp disc.cpp report.cpp third_party/qrcodegen/qrcodegen.c)
target_compile_definitions(launcher PRIVATE AW_NX_VERSION="${AW_NX_VERSION}")
target_compile_options(launcher PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
target_link_options(launcher PRIVATE "LINKER:--gc-sections")

# AW_NX_ICON: a 256x256 JPEG of the player's own for the Homebrew Menu
# (switch/windows/build.ps1 -Icon makes one from a PNG); switch/icon.jpg
# otherwise, then devkitPro's.
set(AW_NX_ICON "" CACHE FILEPATH "The launcher's icon: a 256x256 JPEG")
if(AW_NX_ICON AND EXISTS "${AW_NX_ICON}")
    set(NRO_ICON "${AW_NX_ICON}")
else()
    set(NRO_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../icon.jpg")
    if(NOT EXISTS "${NRO_ICON}")
        set(NRO_ICON "${NX_DEFAULT_ICON}")
    endif()
endif()
message(STATUS "aw-nx launcher icon: ${NRO_ICON}")
# The Switch 2's is aw-nx2 (sdmc:/switch/aw-nx2/aw-nx2.nro, its files in
# sdmc:/aw-nx2), so one card can carry both builds.
if(NINTENDO_SWITCH2)
    set(AW_NX_NAME aw-nx2)
else()
    set(AW_NX_NAME aw-nx)
endif()
nx_generate_nacp(OUTPUT "${CMAKE_BINARY_DIR}/${AW_NX_NAME}.nacp"
    NAME "Call of Duty: Advanced Warfare" AUTHOR "${AW_NX_NAME}" VERSION "${AW_NX_VERSION}")
nx_create_nro(launcher
    OUTPUT "${CMAKE_BINARY_DIR}/${AW_NX_NAME}.nro"
    NACP "${CMAKE_BINARY_DIR}/${AW_NX_NAME}.nacp"
    ICON "${NRO_ICON}")
