# textlab: the text rendering comparison tool (spec §10.4). Draws the same
# code with our MSDF generator and our coverage rasterizer, side by side.
add_executable(textlab main.cpp)
target_link_libraries(textlab PRIVATE osmium_core osmium_platform osmium_render osmium_text osmium_editor)
# Reads the bundled font straight from the source tree.
target_compile_definitions(textlab PRIVATE "OSMIUM_ASSETS_DIR=\"${PROJECT_SOURCE_DIR}/assets\"")

# As for the osmium executable: D3D12 Agility SDK exports (Windows only).
target_link_libraries(textlab PRIVATE slag::slag)
if(SLAG_BACKEND_D3D12)
    target_compile_definitions(textlab PRIVATE OSMIUM_AGILITY_SDK_VERSION=${SLAG_AGILITY_SDK_VERSION})
    slag_copy_agility_runtime(textlab)
endif()
