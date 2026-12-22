#pragma once

// The bar along the bottom of the window. On the left: what's open, or a
// message that takes its place (loading, an error). On the right: details
// (for now, the line count; later the cursor position and the like).

#include "core/Error.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <string>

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

    // One line high; the width is whatever there is.
    ui::Size naturalSize() const override;
    Result<void> draw(render::DrawList& list) override;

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
};

} // namespace osmium::editor
