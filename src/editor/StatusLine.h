#pragma once

// The bar along the bottom of the window. On the left: what's open, or a
// message that takes its place (loading, an error). On the right: how many
// problems there are, which can be clicked, and details
// (for now, the line count; later the cursor position and the like).

#include "core/Error.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <cstddef>
#include <functional>
#include <string>
#include <utility>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct StatusLineStyle
{
    float fontSize = 13.0f;   // in logical units: multiplied by the display scale
    float lineSpacing = 1.7f; // the bar's height, as a multiple of the font size
};

enum class StatusKind
{
    Normal,
    Error,
};

class StatusLine : public ui::Widget
{
public:
    explicit StatusLine(TextPainter& painter, const Theme& theme, StatusLineStyle style = {});

    void setText(std::string text, StatusKind kind = StatusKind::Normal);
    void setDetail(std::string text);
    void setProblems(size_t errors, size_t warnings); // nothing is shown of 0
    void setOnProblems(std::function<void()> callback) // they were clicked
    {
        onProblems = std::move(callback);
    }

    // One line high; the width is whatever there is.
    ui::Size naturalSize() const override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    void pointerLeft() override;

protected:
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const;

    TextPainter& painter;
    const Theme& theme;
    StatusLineStyle style;
    std::string text;
    StatusKind kind = StatusKind::Normal;
    std::string detail;
    std::string errors; // "2 errors", or empty
    std::string warnings;
    std::function<void()> onProblems;
    ui::Rect problemsRect; // where they were drawn
    bool isHovered = false; // they are
    bool isPressed = false;
};

} // namespace osmium::editor
