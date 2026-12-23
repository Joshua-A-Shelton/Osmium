#pragma once

// An open menu: an overlay (ui::Tree) below its title, or where the pointer
// is, for a right click's. What's in it is Menu.h's. It goes above that place
// if there's more room, and if it still doesn't fit, it scrolls.

#include "core/Error.h"
#include "editor/Commands.h"
#include "editor/Menu.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct MenuPopupStyle
{
    // Sizes in logical units: multiplied by the display scale.
    float padding = 5.0f;
    float fontSize = 13.0f;
    float lineSpacing = 1.9f;   // a row's height, as a multiple of the font size
    float separatorHeight = 9.0f; // of a row with a line
};

class MenuPopup : public ui::Widget
{
public:
    // `anchor` is its title in the menu bar, or without a size, a point.
    MenuPopup(TextPainter& painter, const Theme& theme, std::vector<MenuRow> rows, const ui::Rect& anchor,
              MenuPopupStyle style = {});

    // Called to close it: with the command to run after that, or "" if the
    // user just left.
    void setOnClose(std::function<void(std::string command)> callback)
    {
        onClose = std::move(callback);
    }
    // Called for the menu beside it: -1 for the one before, 1 for the next.
    void setOnSideways(std::function<void(int direction)> callback)
    {
        onSideways = std::move(callback);
    }
    void selectFirst();
    // Where a row is; it may be scrolled out of sight.
    ui::Rect rowRect(size_t row) const;

    ui::Rect overlayRect(const ui::Rect& window) const override;
    bool pressedOutside() override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override
    {
        return menuContext;
    }
    bool takesFocus() const override
    {
        return true;
    }
    void pointerLeft() override;

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const;
    float padding() const;
    float rowHeight(const MenuRow& row) const;
    float contentHeight() const;
    std::optional<size_t> commandAt(float x, float y) const;
    void select(std::optional<size_t> row);
    void close(std::string command);
    void clampScroll();

    TextPainter& painter;
    const Theme& theme;
    MenuPopupStyle style;
    std::vector<MenuRow> rows;
    ui::Rect anchor;
    std::function<void(std::string)> onClose;
    std::function<void(int)> onSideways;
    std::optional<size_t> selected; // by the keyboard or the pointer
    std::optional<size_t> pressed;  // a row runs when released where pressed
    float scroll = 0;               // in pixels
};

} // namespace osmium::editor
