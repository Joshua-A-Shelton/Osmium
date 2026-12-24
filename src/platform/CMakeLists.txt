# platform: windows and events through SDL3 (spec §6.3). SDL is linked
# PRIVATE, so modules above can't include SDL headers by accident.
add_library(osmium_platform STATIC
    Arguments.cpp
    DesktopDrag.h
    DesktopDrag.cpp
    Event.h
    Platform.h
    Platform.cpp
    Process.h)
if(WIN32)
    target_sources(osmium_platform PRIVATE ProcessWindows.cpp)
else()
    target_sources(osmium_platform PRIVATE ProcessLinux.cpp)
endif()
target_link_libraries(osmium_platform
    PUBLIC osmium_core
    PRIVATE SDL3::SDL3-static)
if(WIN32)
    target_link_libraries(osmium_platform PRIVATE dwmapi) # part of Windows
endif()

# Dragging tabs between windows on Wayland, which SDL can't start (spec
# §10.5). wayland-scanner and libwayland's headers are needed to build it;
# the library itself is loaded at run time, so Osmium also starts without it.
# If they're missing, it's built without, and a tab that's dropped outside
# still gets a window of its own.
if(UNIX AND NOT APPLE)
    find_program(OSMIUM_WAYLAND_SCANNER wayland-scanner)
    find_path(OSMIUM_WAYLAND_INCLUDE wayland-client-core.h)
    if(OSMIUM_WAYLAND_SCANNER AND OSMIUM_WAYLAND_INCLUDE)
        set(generated "${CMAKE_CURRENT_BINARY_DIR}/wayland")
        file(MAKE_DIRECTORY "${generated}")
        set(rename "${PROJECT_SOURCE_DIR}/cmake/WaylandProtocol.cmake")
        foreach(xml
                "${sdl3_SOURCE_DIR}/wayland-protocols/wayland.xml"
                "${sdl3_SOURCE_DIR}/wayland-protocols/xdg-shell.xml"
                "${PROJECT_SOURCE_DIR}/third_party/wayland/xdg-toplevel-drag-v1.xml")
            get_filename_component(name "${xml}" NAME_WE)
            set(outputs "${generated}/${name}-protocol.h" "${generated}/${name}-protocol.c")
            add_custom_command(
                OUTPUT ${outputs}
                COMMAND "${CMAKE_COMMAND}" "-DSCANNER=${OSMIUM_WAYLAND_SCANNER}" "-DXML=${xml}"
                        "-DHEADER=${generated}/${name}-protocol.h" "-DCODE=${generated}/${name}-protocol.c"
                        -P "${rename}"
                DEPENDS "${xml}" "${rename}"
                VERBATIM)
            # Included by WaylandDrag.cpp, not compiled on its own.
            set_source_files_properties(${outputs} PROPERTIES HEADER_FILE_ONLY ON)
            target_sources(osmium_platform PRIVATE ${outputs})
        endforeach()
        target_sources(osmium_platform PRIVATE WaylandDrag.h WaylandDrag.cpp)
        target_include_directories(osmium_platform SYSTEM PRIVATE "${generated}" "${OSMIUM_WAYLAND_INCLUDE}")
        target_compile_definitions(osmium_platform PRIVATE OSMIUM_WAYLAND_DRAG=1)
        target_link_libraries(osmium_platform PRIVATE ${CMAKE_DL_LIBS})
    else()
        message(STATUS "Osmium: no wayland-scanner or Wayland headers, so no dragging between windows on Wayland")
    endif()
endif()
