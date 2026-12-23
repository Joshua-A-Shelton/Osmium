#pragma once

// The desktop's own title bar buttons (spec §10.5). KDE exports those of the
// window decoration in use as SVG files, for GTK programs: one for each
// button and state. This reads them, and draws them as textures, each made
// the first time it's needed at a size.

#include "core/Error.h"
#include "editor/Menu.h"
#include "editor/Svg.h"
#include "render/Quad.h"
#include "render/Renderer.h"
#include "ui/Widget.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace osmium::editor {

class ButtonImages
{
public:
    explicit ButtonImages(render::Renderer& renderer);

    // Reads the files in this folder, or if it's empty, uses none. It's all
    // of them or none: they have to look alike. False if they're the same as
    // before.
    bool load(const std::filesystem::path& folder);
    bool available() const
    {
        return !pictures.empty();
    }

    // How big a button is, in logical units.
    ui::Size size(WindowButton button) const;

    struct Look
    {
        bool maximized = false; // the window is
        bool inactive = false;  // another window has the focus
        bool hovered = false;
        bool pressed = false;
    };
    // In whole pixels.
    Result<void> draw(render::DrawList& list, WindowButton button, Look look, const ui::Rect& area);

private:
    static constexpr size_t kindCount = 4;  // close, minimize, maximize, restore
    static constexpr size_t stateCount = 6; // normal, hovered, pressed; then the same for an inactive window
    static constexpr size_t pictureCount = kindCount * stateCount;

    // All pictures at one size, in a texture with a row for each kind.
    struct Sheet
    {
        uint32_t width = 0; // of one picture
        uint32_t height = 0;
        render::TextureSlot texture = 0;
        std::bitset<pictureCount> drawn;
    };
    Result<Sheet*> sheetFor(uint32_t width, uint32_t height);

    render::Renderer& renderer;
    std::vector<std::string> files; // what the pictures were read from
    std::vector<Svg> pictures;      // all of them, or none
    // One or two: a window's display may have another scale than the next's.
    // Textures aren't given back, so they're used again for new pictures.
    std::vector<Sheet> sheets;
};

} // namespace osmium::editor
