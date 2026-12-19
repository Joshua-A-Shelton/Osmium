# render: drawing through Slag (spec §6.3, §10.3).
add_library(osmium_render STATIC
    Renderer.h
    Renderer.cpp)
target_link_libraries(osmium_render
    PUBLIC osmium_core osmium_platform
    PRIVATE slag::slag)
