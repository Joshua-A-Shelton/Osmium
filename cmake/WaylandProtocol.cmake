# Runs wayland-scanner on a protocol file, for src/platform/WaylandDrag.cpp.
# Two things are changed in what it writes:
# - Every interface is renamed osmium_<name>_interface, as SDL has its own
#   copies of them in the same executable.
# - It needs only wayland-client-core.h, and is meant to be included in one
#   C++ file.
#
#   cmake -DSCANNER=<wayland-scanner> -DXML=<protocol.xml> -DHEADER=<out.h>
#         -DCODE=<out.c> -P WaylandProtocol.cmake

foreach(output HEADER CODE)
    set(mode client-header)
    if(output STREQUAL "CODE")
        set(mode private-code)
    endif()
    execute_process(COMMAND "${SCANNER}" ${mode} "${XML}" "${${output}}.tmp" RESULT_VARIABLE failed)
    if(failed)
        message(FATAL_ERROR "wayland-scanner ${mode} failed for ${XML}")
    endif()
    file(READ "${${output}}.tmp" text)
    string(REGEX REPLACE "([^a-z_])((wl|xdg)_[a-z0-9_]+_interface)" "\\1osmium_\\2" text "${text}")
    string(REPLACE "#include \"wayland-client.h\"" "#include <wayland-client-core.h>" text "${text}")
    # GCC ignores this on a constant in a C++ file, and warns that it does.
    string(REPLACE "__attribute__ ((visibility(\"hidden\")))" "" text "${text}")
    file(WRITE "${${output}}" "${text}")
    file(REMOVE "${${output}}.tmp")
endforeach()
