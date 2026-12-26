#pragma once

// The rows of a ResultList, for a panel to have in itself: draws those in
// view, scrolls them, and takes the keys ("results.") and the mouse.

#include "core/Error.h"
#include "editor/ResultList.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "platform/Platform.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace osmium::editor {

class ResultRows
{
public:
    // Sizes; the colors are the Theme's.
    struct Style
    {
        float fontSize = 13.0f;   // in logical units: multiplied by the display scale
        float lineSpacing = 1.7f; // a row's height, as a multiple of the font size
    };
    struct Host
    {
        std::function<void()> openSelected; // which is a line
        std::function<void()> redraw;
    };

    ResultRows(TextPainter& painter, const Theme& theme, ResultList& list, Host host, Style style);

    void place(const ui::Rect& area, float displayScale);
    const ui::Rect& bounds() const
    {
        return area;
    }
    LineMetrics metrics(float displayScale) const;
    void scrollToTop()
    {
        scrollRow = 0;
    }
    void revealSelected();
    // False if it isn't one of the rows' commands.
    bool runCommand(std::string_view name);
    // The panel's mouse events.
    void press(const platform::Event& event);
    void pointerAt(float x, float y);
    void pointerLeft();
    void wheel(const platform::Event& event);

    Result<void> draw(render::DrawList& list, bool hasFocus);

private:
    double visibleRows() const; // with a part of one, maybe
    double scroll() const;      // as far as there are rows for
    ui::Rect rowRect(size_t row) const;
    std::optional<size_t> rowAt(float x, float y) const;
    void setHover(std::optional<size_t> row);
    Result<void> drawRow(render::DrawList& list, size_t row, bool hasFocus, uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    ResultList& results;
    Host host;
    Style style;
    ui::Rect area;
    float displayScale = 1.0f;
    double scrollRow = 0; // the one at the top
    std::optional<size_t> hover;
};

} // namespace osmium::editor
