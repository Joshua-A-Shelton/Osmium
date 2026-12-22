#pragma once

// The row of tabs above a pane's text. It only shows what it's told and
// reports clicks: the tabs are the Workspace's.
//
// Each tab has the file's name and a × that closes it; a ● stands in the
// ×'s place while there are unsaved changes, until the pointer is over it.
// If the tabs don't fit, the wheel scrolls them, and the active one is
// kept in view. With no tabs, the bar takes no space.

#include "core/Error.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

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

    // Where a tab, and its ×, are in the window.
    ui::Rect tabRect(size_t index) const;
    ui::Rect closeRect(size_t index) const;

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
    float tabWidth(size_t index) const;
    Hit hitAt(float x, float y) const;
    void setHover(Hit hit);
    void clampScroll();
    void revealActive();

    TextPainter& painter;
    const Theme& theme;
    TabBarStyle style;
    std::function<void(uint64_t)> onActivate;
    std::function<void(uint64_t)> onClose;
    std::vector<Tab> tabs;
    uint64_t activeId = 0;
    bool paneFocused = true;
    float scroll = 0; // how far the tabs are moved left, in pixels
    Hit hover;
    // A tab closes when the button is released where it was pressed, so
    // it's possible to change one's mind.
    std::optional<Hit> pressed;
};

} // namespace osmium::editor
