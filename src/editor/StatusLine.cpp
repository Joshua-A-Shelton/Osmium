#include "editor/StatusLine.h"

#include "editor/Document.h"

#include <algorithm>
#include <cmath>
#include <format>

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

void StatusLine::setProblems(size_t errorCount, size_t warningCount)
{
    auto counted = [](size_t count, std::string_view what) {
        return count == 0 ? std::string() : std::format("{} {}{}", count, what, count == 1 ? "" : "s");
    };
    std::string newErrors = counted(errorCount, "error");
    std::string newWarnings = counted(warningCount, "warning");
    if (newErrors != errors || newWarnings != warnings)
    {
        errors = std::move(newErrors);
        warnings = std::move(newWarnings);
        requestRedraw();
    }
}

bool StatusLine::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    bool isOn = problemsRect.contains(event.x, event.y);
    switch (event.type)
    {
    case EventType::MouseMoved:
        if (std::exchange(isHovered, isOn) != isOn)
        {
            requestRedraw();
        }
        return true;
    case EventType::MouseDown:
        isPressed = isOn && event.button == platform::MouseButton::Left;
        return true;
    case EventType::MouseUp:
        if (std::exchange(isPressed, false) && isOn && onProblems)
        {
            onProblems();
        }
        return true;
    default:
        return false;
    }
}

void StatusLine::pointerLeft()
{
    if (std::exchange(isHovered, false))
    {
        requestRedraw();
    }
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
    float detailWidth = painter.width(detail, m);
    float detailX = std::round(right - detailWidth);
    if (Result<void> drawn = painter.drawLine(list, detail, m, tabWidth, detailX, baseline, x, right, theme.mutedText, clip);
        !drawn)
    {
        return drawn;
    }
    float textRight = detail.empty() ? right : detailX - 2.0f * m.advance;

    problemsRect = {};
    if (!errors.empty() || !warnings.empty())
    {
        float gap = errors.empty() || warnings.empty() ? 0 : 1.5f * m.advance;
        float problemsWidth = painter.width(errors, m) + gap + painter.width(warnings, m) + 2.0f * m.advance;
        float left = std::max(x, std::round(textRight - problemsWidth));
        problemsRect = {left, y, problemsWidth, height};
        if (isHovered)
        {
            list.addRect(left, y, problemsWidth, height, theme.hover, 0, clip);
        }
        float errorsX = left + m.advance;
        Result<void> drawn = painter.drawLine(list, errors, m, tabWidth, errorsX, baseline, x, right, theme.error, clip);
        if (drawn)
        {
            drawn = painter.drawLine(list, warnings, m, tabWidth, errorsX + painter.width(errors, m) + gap, baseline, x,
                                     right, theme.warning, clip);
        }
        if (!drawn)
        {
            return drawn;
        }
        textRight = left - m.advance;
    }
    render::Color color = kind == StatusKind::Error ? theme.error : theme.mutedText;
    return painter.drawLine(list, text, m, tabWidth, x + padding, baseline, x, std::max(x, textRight), color, clip);
}

} // namespace osmium::editor
