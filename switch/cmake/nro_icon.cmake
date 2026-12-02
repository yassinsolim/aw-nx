# The Homebrew Menu icon of an aw-nx NRO, for the program (switch/) and the
# launcher (switch/launcher/), on the Switch and the Switch 2 alike.
#
#   include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/nro_icon.cmake")   # from the launcher
#   aw_nx_nro_icon(NRO_ICON)
#
# The icon is switch/icon.jpg (tools/nro_icon.py writes it from our own art),
# or AW_NX_ICON when a player gives a 256x256 JPEG of their own
# (switch/windows/build.ps1 -Icon). It is never libnx's default icon: a build
# without the file stops here, because an NRO that quietly carries the default
# icon is a release that looks like someone else's.
set(AW_NX_ICON "" CACHE FILEPATH "A 256x256 JPEG for the Homebrew Menu, instead of switch/icon.jpg")

function(aw_nx_nro_icon result)
    if(AW_NX_ICON)
        if(NOT EXISTS "${AW_NX_ICON}")
            message(FATAL_ERROR "AW_NX_ICON is set to ${AW_NX_ICON}, which is not there. "
                "Give a 256x256 JPEG, or unset it to use switch/icon.jpg.")
        endif()
        set(icon "${AW_NX_ICON}")
    else()
        get_filename_component(icon "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../icon.jpg" ABSOLUTE)
        if(NOT EXISTS "${icon}")
            message(FATAL_ERROR "switch/icon.jpg is missing, so the NRO would carry libnx's default icon. "
                "Restore it from the repository (git checkout -- switch/icon.jpg) or write it with "
                "python3 tools/nro_icon.py; AW_NX_ICON=<a 256x256 JPEG> uses another.")
        endif()
    endif()
    # A new picture is made into the NRO again at the next build (nx_create_nro
    # depends on the file); a deleted one stops the next configure.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${icon}")
    message(STATUS "aw-nx NRO icon: ${icon}")
    set(${result} "${icon}" PARENT_SCOPE)
endfunction()
