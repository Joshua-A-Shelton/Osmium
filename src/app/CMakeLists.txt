# app: the osmium executable; startup and the main loop (spec §6.3).
add_executable(osmium
    AppWindow.h
    AppWindow.cpp
    CarriedTab.h
    CarriedTab.cpp
    main.cpp)
target_link_libraries(osmium PRIVATE osmium_core osmium_platform osmium_project osmium_render osmium_ui osmium_editor)
# The bundled font is read from the source tree until packaging installs
# assets next to the executable.
target_compile_definitions(osmium PRIVATE "OSMIUM_ASSETS_DIR=\"${PROJECT_SOURCE_DIR}/assets\"")

# So is the program that runs plugins, in the build folder.
target_compile_definitions(osmium PRIVATE "OSMIUM_PLUGIN_HOST=\"${OSMIUM_PLUGIN_HOST}\"")
if(TARGET osmium_plugin_host)
    add_dependencies(osmium osmium_plugin_host)
endif()

# Slag's header for the D3D12 Agility SDK exports, which must live in the
# executable itself. Only Windows uses it.
target_link_libraries(osmium PRIVATE slag::slag)
if(SLAG_BACKEND_D3D12)
    target_compile_definitions(osmium PRIVATE OSMIUM_AGILITY_SDK_VERSION=${SLAG_AGILITY_SDK_VERSION})
    slag_copy_agility_runtime(osmium)
endif()
