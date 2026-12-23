#pragma once

// The row of tabs above a pane's text, or in a document window's title bar
// (TitleBar.h). It only shows what it's told and
// reports clicks: the tabs are the Workspace's.
//
// Each tab has the file's name and a × that closes it; a ● stands in the
// ×'s place while there are unsaved changes, until the pointer is over it.
// If the tabs don't fit, the wheel scrolls them, and the active one is
// kept in view. With no tabs, the bar takes no space.
//
// Moving a tab with the button held starts dragging it (TabDrag.h). Where
// it can be dropped, this bar included, is the PaneArea's to say. While
// it's over a bar, that one shows it at the pointer, and the other tabs
// slide aside to leave a gap where it would go.

#include "core/Error.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct TabBarStyle
{
    float fontSize = 13.0f;   // in logical units: multiplied by the display scale
    float lineSpacing = 2.4f; // the bar's height, as a multiple of the font size
};

// For a bar that isn't the usual color.
struct BarColors
{
    render::Color back;
    render::Color text;
    // Under the pointer: it's put over `back`.
    render::Color hover() const
    {
        return {text.r, text.g, text.b, 0.12f};
    }
};

class TabBar : public ui::Widget
{
public:
    struct Tab
    {
        uint64_t id = 0;
        std::string title;
        bool modified = false;
        bool operator==(const Tab&) const = default;
    };

    explicit TabBar(TextPainter& painter, const Theme& theme, TabBarStyle style = {});

    void setTabs(std::vector<Tab> tabs, uint64_t activeId);
    // Colors to use instead of the theme's, for all but the active tab. They
    // must stay where they are.
    void setColors(const BarColors* colors)
    {
        ownColors = colors;
    }
    // Whether its pane has the focus: the active tab is marked more clearly.
    void setFocused(bool focused);
    void setOnActivate(std::function<void(uint64_t id)> callback)
    {
        onActivate = std::move(callback);
    }
    void setOnClose(std::function<void(uint64_t id)> callback)
    {
        onClose = std::move(callback);
    }

    // --- Dragging ---
    struct Dragged
    {
        Tab tab;
        float left = 0;    // where its left end would be, by the pointer
        bool over = false; // this bar; if not, it's elsewhere
        bool operator==(const Dragged&) const = default;
    };
    // The tab that's being dragged, from this bar or another; null when it's
    // over, before the tabs change if it was dropped.
    void setDragged(std::optional<Dragged> tab);
    // If it were dropped with its left end here: which tab it would go in
    // front of (the number of tabs, to go last).
    size_t dropIndex(const Tab& tab, float left) const;

    ui::Size naturalSize() const override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    void pointerLeft() override;

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    // What's under the pointer.
    struct Hit
    {
        uint64_t id = 0; // the tab, or 0 for none
        bool close = false;
        bool operator==(const Hit&) const = default;
    };

    LineMetrics metrics() const;
    float tabWidth(const Tab& tab) const;
    // Where a tab belongs in the window, whatever is being dragged, and the
    // × of a tab that's there.
    ui::Rect tabRect(size_t index) const;
    ui::Rect closeRect(const ui::Rect& tab) const;
    float insideBar(const Tab& tab, float left) const; // as close to `left` as fits
    // Moves the tabs a little closer to where they should be now.
    void slide();
    Result<void> drawTab(render::DrawList& list, const Tab& tab, const ui::Rect& area, bool isActive, uint16_t clip);
    Hit hitAt(float x, float y) const;
    void setHover(Hit hit);
    float totalWidth() const; // of all tabs
    // The room a tab needs that's dragged here from another row, or 0.
    float guestWidth() const;
    void clampScroll();
    void revealActive();

    TextPainter& painter;
    const Theme& theme;
    TabBarStyle style;
    const BarColors* ownColors = nullptr;
    std::function<void(uint64_t)> onActivate;
    std::function<void(uint64_t)> onClose;
    std::vector<Tab> tabs;
    uint64_t activeId = 0;
    bool paneFocused = true;
    float scroll = 0; // how far the tabs are moved left, in pixels
    // How far each tab is from its tabRect() for now, to the right.
    std::vector<float> offsets;
    std::optional<std::chrono::steady_clock::time_point> slidAt; // while any is on its way
    std::optional<Dragged> dragged;
    float shownWidth = 0; // the bar's, when the active tab was last scrolled into view for it
    Hit hover;
    // A tab closes when the button is released where it was pressed, so
    // it's possible to change one's mind.
    std::optional<Hit> pressed;
    // A tab pressed with the left button, and where: dragged once the
    // pointer has moved a little.
    struct Grab
    {
        uint64_t id = 0;
        float x = 0;
        float y = 0;
        float fromLeft = 0; // of the tab
    };
    std::optional<Grab> grab;
};

} // namespace osmium::editor
