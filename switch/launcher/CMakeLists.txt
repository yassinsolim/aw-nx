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
# The HOME tile's title id (switch/TILE_ID; the Switch 2 has no tile): the launcher
# knows it was started from the tile by its own program id.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../TILE_ID" AW_NX_TILE_ID LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../TILE_ID")

add_executable(launcher main.cpp content.cpp disc.cpp report.cpp third_party/qrcodegen/qrcodegen.c)
target_compile_definitions(launcher PRIVATE AW_NX_VERSION="${AW_NX_VERSION}")
if(NOT NINTENDO_SWITCH2)
    string(LENGTH "${AW_NX_TILE_ID}" tile_id_length)
    if(NOT tile_id_length EQUAL 16 OR NOT AW_NX_TILE_ID MATCHES "^[0-9A-Fa-f]+$")
        message(FATAL_ERROR "switch/TILE_ID must hold sixteen hexadecimal digits, not '${AW_NX_TILE_ID}'")
    endif()
    target_compile_definitions(launcher PRIVATE AW_NX_TILE_ID=0x${AW_NX_TILE_ID}ULL)
endif()
target_compile_options(launcher PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
target_link_options(launcher PRIVATE "LINKER:--gc-sections")

# The icon: switch/icon.jpg, or AW_NX_ICON, a 256x256 JPEG of the player's own
# (switch/windows/build.ps1 -Icon makes one from a PNG). Never devkitPro's:
# without either the configure stops (switch/cmake/nro_icon.cmake).
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/nro_icon.cmake")
aw_nx_nro_icon(NRO_ICON)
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
