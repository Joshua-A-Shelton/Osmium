# app: the osmium executable; startup and the main loop (spec §6.3).
add_executable(osmium main.cpp)
target_link_libraries(osmium PRIVATE osmium_core osmium_platform osmium_render)

# Slag's header for the D3D12 Agility SDK exports, which must live in the
# executable itself. Only Windows uses it.
target_link_libraries(osmium PRIVATE slag::slag)
if(SLAG_BACKEND_D3D12)
    target_compile_definitions(osmium PRIVATE OSMIUM_AGILITY_SDK_VERSION=${SLAG_AGILITY_SDK_VERSION})
    slag_copy_agility_runtime(osmium)
endif()
