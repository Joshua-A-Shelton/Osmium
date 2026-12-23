#include "editor/TextButtons.h"

#include "editor/Document.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4; // there are none

} // namespace

float TextButtons::widthOf(std::string_view label, const TextPainter& painter, const LineMetrics& metrics)
{
    return std::round(painter.width(label, metrics) + 2.0f * metrics.advance);
}

std::string_view TextButtons::commandAt(float x, float y) const
{
    auto found = std::ranges::find_if(buttons, [&](const Button& button) { return button.rect.contains(x, y); });
    return found != buttons.end() ? found->command : std::string_view();
}

void TextButtons::press(const platform::Event& event)
{
    pressed = event.button == platform::MouseButton::Left ? commandAt(event.x, event.y) : std::string_view();
}

std::string_view TextButtons::release(const platform::Event& event)
{
    std::string_view command = std::exchange(pressed, {});
    return command == commandAt(event.x, event.y) ? command : std::string_view();
}

bool TextButtons::pointerAt(float x, float y)
{
    std::string_view before = std::exchange(hovered, commandAt(x, y));
    return hovered != before;
}

bool TextButtons::pointerLeft()
{
    return !std::exchange(hovered, {}).empty();
}

Result<void> TextButtons::draw(render::DrawList& list, TextPainter& painter, const Theme& theme,
                               const LineMetrics& metrics, float displayScale, uint16_t clip) const
{
    uint8_t radius = static_cast<uint8_t>(std::round(3.0f * displayScale));
    for (const Button& button : buttons)
    {
        const ui::Rect& area = button.rect;
        if (button.isOn || button.command == hovered)
        {
            list.addRect(area.x, area.y, area.width, area.height, button.isOn ? theme.selection : theme.border, radius,
                         clip);
        }
        Result<void> drawn = painter.drawLine(list, button.label, metrics, tabWidth, std::round(area.x + metrics.advance),
                                              area.y + metrics.baseline, area.x, area.x + area.width,
                                              button.isOn ? theme.text : theme.mutedText, clip);
        if (!drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
