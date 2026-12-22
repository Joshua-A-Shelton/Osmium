# render: drawing through Slag (spec §6.3, §10.3).
add_library(osmium_render STATIC
    EmbeddedShader.h
    FramePacer.h
    FramePacer.cpp
    Quad.h
    Quad.cpp
    Renderer.h
    Renderer.cpp
    RendererInternal.h
    WindowRenderer.h
    WindowRenderer.cpp
    shaders/Quad.slang)
target_link_libraries(osmium_render
    PUBLIC osmium_core osmium_platform
    PRIVATE slag::slag)

# The generated shader sources include "render/EmbeddedShader.h".
include(OsmiumShaders)
osmium_embed_shader(osmium_render SOURCE shaders/Quad.slang ENTRY vertexMain STAGE vertex NAME quadVertexShader)
osmium_embed_shader(osmium_render SOURCE shaders/Quad.slang ENTRY pixelMain STAGE pixel NAME quadPixelShader)
