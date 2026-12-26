#include "editor/NoticeView.h"

#include "editor/TextButtons.h"
#include "editor/WrappedText.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
constexpr size_t mostLines = 8;
constexpr float closeSize = 9.0f; // of the X, in logical pixels

} // namespace

NoticeView::NoticeView(TextPainter& textPainter, const Theme& colors, Host viewHost, NoticeStyle viewStyle)
    : painter(textPainter), theme(colors), host(std::move(viewHost)), style(viewStyle)
{
}

LineMetrics NoticeView::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

float NoticeView::pixels(float logical) const
{
    return std::round(logical * displayScale());
}

void NoticeView::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

void NoticeView::setNotices(std::span<const Notice> shown)
{
    notices.assign(shown.begin(), shown.end());
    hovered.reset();
    pressed.reset();
    requestLayout();
}

// --- Layout -----------------------------------------------------------------------

std::vector<std::string> NoticeView::linesOf(const Notice& notice) const
{
    LineMetrics m = metrics();
    float width = pixels(style.width) - 3.0f * pixels(style.padding) - pixels(closeSize);
    return wrapped(notice.text, width, mostLines, [&](std::string_view text) { return painter.width(text, m); });
}

float NoticeView::heightOf(const Notice& notice, size_t lineCount) const
{
    size_t rows = lineCount + (notice.buttons.empty() ? 0 : 1);
    return static_cast<float>(rows) * metrics().lineHeight + 2.0f * pixels(style.padding) +
           (notice.buttons.empty() ? 0 : std::round(pixels(style.padding) / 2.0f));
}

ui::Rect NoticeView::placeIn(const ui::Rect& area) const
{
    if (notices.empty())
    {
        return {area.x, area.y, 0, 0};
    }
    float margin = pixels(style.margin);
    float height = 0;
    for (const Notice& notice : notices)
    {
        height += heightOf(notice, linesOf(notice).size()) + margin;
    }
    float width = std::min(pixels(style.width) + margin, area.width);
    height = std::min(height, area.height);
    return {area.x + area.width - width, area.y + area.height - height, width, height};
}

void NoticeView::layout()
{
    boxes.clear();
    buttons.clear();
    LineMetrics m = metrics();
    float margin = pixels(style.margin);
    float padding = pixels(style.padding);
    float width = std::max(0.0f, bounds().width - margin);
    float bottom = bounds().y + bounds().height;
    // From the bottom up, with the latest there.
    for (auto notice = notices.rbegin(); notice != notices.rend(); ++notice)
    {
        std::vector<std::string> lines = linesOf(*notice);
        float height = heightOf(*notice, lines.size());
        bottom -= margin + height;
        ui::Rect box = {bounds().x, bottom, width, height};
        boxes.push_back({box, std::move(lines), notice->isError});
        float closeWidth = pixels(closeSize) + 2.0f * std::round(padding / 2.0f);
        buttons.push_back({{box.x + box.width - closeWidth - std::round(padding / 2.0f), box.y + std::round(padding / 2.0f),
                            closeWidth, closeWidth},
                           "", "", notice->number});
        float right = box.x + box.width - padding;
        for (auto button = notice->buttons.rbegin(); button != notice->buttons.rend(); ++button)
        {
            float buttonWidth = TextButtons::widthOf(button->label, painter, m);
            right -= buttonWidth;
            buttons.push_back({{right, box.y + box.height - padding - m.lineHeight, buttonWidth, m.lineHeight},
                               button->label, button->command, notice->number, button->run});
            right -= padding;
        }
    }
}

// --- The mouse --------------------------------------------------------------------

std::optional<size_t> NoticeView::buttonAt(float x, float y) const
{
    auto found = std::ranges::find_if(buttons, [&](const Button& button) { return button.rect.contains(x, y); });
    return found != buttons.end() ? std::optional(static_cast<size_t>(found - buttons.begin())) : std::nullopt;
}

bool NoticeView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    switch (event.type)
    {
    case EventType::MouseDown:
        pressed = event.button == platform::MouseButton::Left ? buttonAt(event.x, event.y) : std::nullopt;
        return true;
    case EventType::MouseUp:
        if (std::optional<size_t> button = std::exchange(pressed, std::nullopt); button && button == buttonAt(event.x, event.y))
        {
            Button used = buttons[*button]; // it's gone once the notice is closed
            host.close(used.notice);
            if (used.run)
            {
                used.run();
            }
            else if (!used.command.empty())
            {
                host.run(used.command);
            }
        }
        return true;
    case EventType::MouseMoved:
        if (std::optional<size_t> before = std::exchange(hovered, buttonAt(event.x, event.y)); hovered != before)
        {
            requestRedraw();
        }
        return true;
    case EventType::Wheel:
        return true;
    default:
        return false;
    }
}

void NoticeView::pointerLeft()
{
    if (std::exchange(hovered, std::nullopt))
    {
        requestRedraw();
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<void> NoticeView::draw(render::DrawList& list)
{
    if (notices.empty())
    {
        return {};
    }
    LineMetrics m = metrics();
    float edge = std::max(1.0f, pixels(1.0f));
    float padding = pixels(style.padding);
    uint8_t radius = static_cast<uint8_t>(pixels(4.0f));
    uint16_t clip = list.addClip(bounds().x - edge, bounds().y - edge, bounds().width + 2.0f * edge,
                                 bounds().height + 2.0f * edge);
    for (const Box& box : boxes)
    {
        const ui::Rect& r = box.rect;
        list.addRect(r.x - edge, r.y - edge, r.width + 2.0f * edge, r.height + 2.0f * edge,
                     box.isError ? theme.error : theme.border, static_cast<uint8_t>(radius + edge), clip);
        list.addRect(r.x, r.y, r.width, r.height, theme.popup, radius, clip);
        float y = r.y + padding;
        for (const std::string& line : box.lines)
        {
            if (Result<void> drawn = painter.drawLine(list, line, m, tabWidth, r.x + padding, y + m.baseline, r.x,
                                                      r.x + r.width, theme.text, clip);
                !drawn)
            {
                return drawn;
            }
            y += m.lineHeight;
        }
    }
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        const Button& button = buttons[i];
        const ui::Rect& r = button.rect;
        bool isClose = button.label.empty();
        if (!isClose || hovered == i)
        {
            list.addRect(r.x, r.y, r.width, r.height, hovered == i ? theme.selection : theme.hover,
                         static_cast<uint8_t>(pixels(3.0f)), clip);
        }
        if (isClose)
        {
            // Two slanted lines, row by row.
            float size = pixels(closeSize);
            float x = std::round(r.x + (r.width - size) / 2.0f);
            float y = std::round(r.y + (r.height - size) / 2.0f);
            for (float row = 0; row < size; ++row)
            {
                list.addRect(x + row - 0.25f * edge, y + row, 1.5f * edge, 1, theme.mutedText, 0, clip);
                list.addRect(x + size - 1 - row - 0.25f * edge, y + row, 1.5f * edge, 1, theme.mutedText, 0, clip);
            }
        }
        else if (Result<void> drawn = painter.drawLine(list, button.label, m, tabWidth, std::round(r.x + m.advance),
                                                       r.y + m.baseline, r.x, r.x + r.width, theme.text, clip);
                 !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
