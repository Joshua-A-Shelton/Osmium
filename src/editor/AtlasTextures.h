#pragma once

// Keeps GPU textures in step with a glyph atlas (spec §10.4): one texture
// per atlas page, created the first time a glyph on that page is drawn,
// and each frame the pages' changed regions are copied over. The atlas
// (text) knows nothing of the GPU and the renderer knows nothing of
// glyphs; this is where the two meet.

#include "core/Error.h"
#include "render/Renderer.h"
#include "text/GlyphAtlas.h"

#include <vector>

namespace osmium::editor {

class AtlasTextures
{
public:
    AtlasTextures(render::Renderer& renderer, render::TextureFormat format);

    // The texture holding `page`, created (and the page's texels queued
    // for upload) if it doesn't exist yet.
    Result<render::TextureSlot> slot(const text::GlyphAtlas& atlas, uint16_t page);

    // Queues every page's changed region for the next frame, and marks the
    // atlas clean. Call once per frame, after laying out.
    Result<void> upload(text::GlyphAtlas& atlas);

private:
    render::Renderer& renderer;
    render::TextureFormat format;
    std::vector<render::TextureSlot> slots; // by page
};

} // namespace osmium::editor
