#include "editor/StatusLine.h"

#include "editor/Document.h"

#include <algorithm>
#include <cmath>

namespace osmium::editor {

namespace {
// Tabs in a message (from a file name, say) are expanded like the view's.
constexpr size_t tabWidth = 4;
} // namespace

StatusLine::StatusLine(TextPainter& textPainter, const Theme& colors, StatusLineStyle lineStyle) : painter(textPainter), theme(colors), style(lineStyle)
{
}

void StatusLine::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

LineMetrics StatusLine::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

ui::Size StatusLine::naturalSize() const
{
    return {0, metrics().lineHeight};
}

void StatusLine::setText(std::string newText, StatusKind newKind)
{
    text = std::move(newText);
    kind = newKind;
    requestRedraw();
}

void StatusLine::setDetail(std::string newDetail)
{
    detail = std::move(newDetail);
    requestRedraw();
}

Result<void> StatusLine::draw(render::DrawList& list)
{
    LineMetrics m = metrics();
    auto [x, y, width, height] = bounds();
    list.addRect(x, y, width, height, theme.panel);
    uint16_t clip = list.addClip(x, y, width, height);
    float padding = std::round(m.advance);
    float baseline = y + m.baseline;
    float right = x + width - padding;

    // The detail, right-aligned; the text gets what's left, a column short
    // of it, and is cut off if it doesn't fit.
    float detailWidth = static_cast<float>(columnsOf(detail, tabWidth)) * m.advance;
    float detailX = std::round(right - detailWidth);
    if (Result<void> drawn = painter.drawLine(list, detail, m, tabWidth, detailX, baseline, x, right, theme.mutedText, clip);
        !drawn)
    {
        return drawn;
    }
    float textRight = detail.empty() ? right : detailX - 2.0f * m.advance;
    render::Color color = kind == StatusKind::Error ? theme.error : theme.mutedText;
    return painter.drawLine(list, text, m, tabWidth, x + padding, baseline, x, std::max(x, textRight), color, clip);
}

} // namespace osmium::editor
