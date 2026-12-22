#include "editor/AtlasTextures.h"

namespace osmium::editor {

AtlasTextures::AtlasTextures(render::Renderer& targetRenderer, render::TextureFormat textureFormat)
    : renderer(targetRenderer), format(textureFormat)
{
}

Result<render::TextureSlot> AtlasTextures::slot(const text::GlyphAtlas& atlas, uint16_t page)
{
    while (slots.size() <= page)
    {
        Result<render::TextureSlot> created = renderer.createTexture(format, atlas.pageSize(), atlas.pageSize());
        if (!created)
        {
            return created;
        }
        slots.push_back(*created);
        // Everything already on the page, in one copy: changes made before
        // the page had a texture were cleared without being uploaded.
        size_t newPage = slots.size() - 1;
        Result<void> filled = renderer.updateTexture(*created, 0, 0, atlas.pageSize(), atlas.pageSize(),
                                                     atlas.pageTexels(newPage),
                                                     size_t{atlas.pageSize()} * atlas.bytesPerTexel());
        if (!filled)
        {
            return std::unexpected(filled.error());
        }
    }
    return slots[page];
}

Result<void> AtlasTextures::upload(text::GlyphAtlas& atlas)
{
    size_t rowBytes = size_t{atlas.pageSize()} * atlas.bytesPerTexel();
    for (size_t page = 0; page < atlas.pageCount(); ++page)
    {
        text::DirtyRegion dirty = atlas.dirtyRegion(page);
        // Pages with no texture yet are uploaded whole when they get one.
        if (dirty.empty() || page >= slots.size())
        {
            continue;
        }
        size_t first = dirty.y0 * rowBytes + size_t{dirty.x0} * atlas.bytesPerTexel();
        Result<void> updated = renderer.updateTexture(slots[page], dirty.x0, dirty.y0, dirty.x1 - dirty.x0,
                                                      dirty.y1 - dirty.y0, atlas.pageTexels(page).subspan(first),
                                                      rowBytes);
        if (!updated)
        {
            return updated;
        }
    }
    atlas.clearDirty();
    return {};
}

} // namespace osmium::editor
