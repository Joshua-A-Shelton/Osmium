#include "editor/TabDrag.h"

#include "editor/Document.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t titleTabWidth = 4;      // a tab character in a file name
constexpr float padding = 1.5f;          // columns, on both sides
constexpr float pointerDistance = 14.0f; // logical pixels, so the pointer doesn't cover it
constexpr float areaOpacity = 0.25f;     // of the mark over an area: the text shows through

} // namespace

TabDrag::TabDrag(TabBar::Tab dragged, float grabbed, TextPainter& textPainter, const Theme& colors,
                 const LineMetrics& lineMetrics, float displayScale)
    : tab(std::move(dragged)), grabbedAt(grabbed), painter(textPainter), theme(colors), metrics(lineMetrics),
      scale(displayScale)
{
}

Result<void> TabDrag::draw(render::DrawList& list, float x, float y, const ui::Rect& window,
                           const std::optional<ui::DropPlace>& place) const
{
    if (place && place->shownByWidget)
    {
        return {}; // by the TabBar
    }
    if (place)
    {
        render::Color color = theme.accent;
        color.a *= areaOpacity;
        list.addRect(place->rect.x, place->rect.y, place->rect.width, place->rect.height, color);
    }

    float border = std::max(1.0f, std::round(scale));
    uint8_t radius = static_cast<uint8_t>(std::round(4.0f * scale));
    float width = std::round((static_cast<float>(columnsOf(tab.title, titleTabWidth)) + 2.0f * padding) * metrics.advance);
    // Beside the pointer, but always inside the window.
    auto inside = [&](float at, float length, float start, float end) {
        return std::round(std::max(start, std::min(at + pointerDistance * scale, end - length - border)));
    };
    float left = inside(x, width, window.x, window.x + window.width);
    float top = inside(y, metrics.lineHeight, window.y, window.y + window.height);
    list.addRect(left - border, top - border, width + 2.0f * border, metrics.lineHeight + 2.0f * border, theme.border,
                 static_cast<uint8_t>(radius + border));
    list.addRect(left, top, width, metrics.lineHeight, theme.popup, radius);
    return painter.drawLine(list, tab.title, metrics, titleTabWidth, std::round(left + padding * metrics.advance),
                            top + metrics.baseline, left, left + width, theme.text, 0);
}

} // namespace osmium::editor
