#include "editor/TabBar.h"

#include "editor/Document.h"
#include "editor/TabDrag.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t titleTabWidth = 4; // a tab character in a file name
// A tab, in columns: padding, the title, a gap, the × (three wide, with its
// highlight), and a little padding.
constexpr float leftPadding = 2.0f;
constexpr float closeGap = 0.5f;
constexpr float closeColumns = 3.0f;
constexpr float rightPadding = 0.5f;
constexpr float dragStart = 6.0f; // logical pixels the pointer moves before a press is a drag

} // namespace

TabBar::TabBar(TextPainter& textPainter, const Theme& colors, TabBarStyle barStyle) : painter(textPainter), theme(colors), style(barStyle)
{
}

void TabBar::setTabs(std::vector<Tab> newTabs, uint64_t newActive)
{
    if (newTabs == tabs && newActive == activeId)
    {
        return; // called after every keystroke, and most change nothing here
    }
    bool shownOrHidden = newTabs.empty() != tabs.empty();
    bool moved = newActive != activeId || newTabs.size() != tabs.size();
    tabs = std::move(newTabs);
    activeId = newActive;
    clampScroll();
    if (moved)
    {
        revealActive();
    }
    shownOrHidden ? requestLayout() : requestRedraw();
}

void TabBar::setFocused(bool focused)
{
    if (focused != paneFocused)
    {
        paneFocused = focused;
        requestRedraw();
    }
}

void TabBar::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

LineMetrics TabBar::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

ui::Size TabBar::naturalSize() const
{
    return {0, tabs.empty() ? 0 : metrics().lineHeight};
}

void TabBar::layout()
{
    clampScroll();
    revealActive();
}

float TabBar::tabWidth(size_t index) const
{
    float columns = static_cast<float>(columnsOf(tabs[index].title, titleTabWidth));
    return std::round((leftPadding + columns + closeGap + closeColumns + rightPadding) * metrics().advance);
}

ui::Rect TabBar::tabRect(size_t index) const
{
    float x = bounds().x - scroll;
    for (size_t i = 0; i < index; ++i)
    {
        x += tabWidth(i);
    }
    return {x, bounds().y, tabWidth(index), bounds().height};
}

ui::Rect TabBar::closeRect(size_t index) const
{
    ui::Rect tab = tabRect(index);
    float advance = metrics().advance;
    float size = std::round(closeColumns * advance);
    return {std::round(tab.x + tab.width - rightPadding * advance - size),
            std::round(tab.y + (tab.height - size) / 2.0f), size, size};
}

size_t TabBar::dropIndex(float x) const
{
    size_t index = 0;
    while (index < tabs.size() && x >= tabRect(index).x + tabRect(index).width / 2)
    {
        ++index;
    }
    return index;
}

ui::Rect TabBar::dropLine(size_t index) const
{
    float width = std::max(2.0f, std::round(2.0f * displayScale()));
    float x = bounds().x - scroll;
    for (size_t i = 0; i < std::min(index, tabs.size()); ++i)
    {
        x += tabWidth(i);
    }
    // Centered between two tabs, but all of it in the bar.
    x = std::clamp(std::round(x - width / 2), bounds().x, std::max(bounds().x, bounds().x + bounds().width - width));
    return {x, bounds().y, width, bounds().height};
}

TabBar::Hit TabBar::hitAt(float x, float y) const
{
    if (!bounds().contains(x, y))
    {
        return {};
    }
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        if (tabRect(i).contains(x, y))
        {
            return {tabs[i].id, closeRect(i).contains(x, y)};
        }
    }
    return {};
}

void TabBar::setHover(Hit hit)
{
    if (hit != hover)
    {
        hover = hit;
        requestRedraw();
    }
}

void TabBar::pointerLeft()
{
    setHover({});
}

void TabBar::clampScroll()
{
    float total = 0;
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        total += tabWidth(i);
    }
    scroll = std::round(std::clamp(scroll, 0.0f, std::max(0.0f, total - bounds().width)));
}

void TabBar::revealActive()
{
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        if (tabs[i].id == activeId)
        {
            ui::Rect tab = tabRect(i);
            float right = bounds().x + bounds().width;
            scroll += std::max(0.0f, tab.x + tab.width - right);
            scroll -= std::max(0.0f, bounds().x - tabRect(i).x); // its start, if it doesn't all fit
        }
    }
}

bool TabBar::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    using platform::MouseButton;
    switch (event.type)
    {
    case EventType::MouseDown:
    {
        Hit hit = hitAt(event.x, event.y);
        pressed.reset();
        grab.reset();
        if (hit.id == 0 || event.button == MouseButton::Right)
        {
            return true;
        }
        if (event.button == MouseButton::Middle)
        {
            hit.close = true; // anywhere on the tab
        }
        if (hit.close)
        {
            pressed = hit;
        }
        else
        {
            grab = {hit.id, event.x, event.y};
            if (onActivate)
            {
                onActivate(hit.id);
            }
        }
        return true;
    }
    case EventType::MouseUp:
    {
        grab.reset();
        std::optional<Hit> released = std::exchange(pressed, std::nullopt);
        Hit hit = hitAt(event.x, event.y);
        if (event.button == MouseButton::Middle)
        {
            hit.close = true;
        }
        if (released && hit == *released && onClose)
        {
            onClose(hit.id);
        }
        return true;
    }
    case EventType::MouseMoved:
        if (grab && std::hypot(event.x - grab->x, event.y - grab->y) >= dragStart * displayScale())
        {
            auto tab = std::ranges::find(tabs, std::exchange(grab, std::nullopt)->id, &Tab::id);
            if (tab != tabs.end())
            {
                startDrag(std::make_unique<TabDrag>(tab->id, tab->title, painter, theme, metrics(), displayScale()));
                return true;
            }
        }
        setHover(hitAt(event.x, event.y));
        return true;
    case EventType::Wheel:
    {
        float notches = event.wheelX != 0.0f ? event.wheelX : event.wheelY;
        scroll += notches * 8.0f * metrics().advance;
        clampScroll();
        requestRedraw();
        return true;
    }
    default:
        return false;
    }
}

Result<void> TabBar::draw(render::DrawList& list)
{
    if (tabs.empty())
    {
        return {};
    }
    LineMetrics m = metrics();
    const ui::Rect& bar = bounds();
    list.addRect(bar.x, bar.y, bar.width, bar.height, theme.panel);
    uint16_t clip = list.addClip(bar.x, bar.y, bar.width, bar.height);
    float right = bar.x + bar.width;
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        const Tab& tab = tabs[i];
        ui::Rect area = tabRect(i);
        if (area.x >= right)
        {
            break;
        }
        if (area.x + area.width <= bar.x)
        {
            continue;
        }
        bool isActive = tab.id == activeId;
        bool isHovered = tab.id == hover.id;
        if (isActive || isHovered)
        {
            list.addRect(area.x, area.y, area.width, area.height, isActive ? theme.background : theme.hover, 0,
                         clip);
        }
        if (isActive)
        {
            list.addRect(area.x, area.y, area.width, std::max(1.0f, std::round(2.0f * displayScale())),
                         paneFocused ? theme.accent : theme.faintText, 0, clip);
        }
        render::Color color = isActive ? theme.text : theme.mutedText;
        float baseline = area.y + m.baseline;
        if (Result<void> drawn = painter.drawLine(list, tab.title, m, titleTabWidth,
                                                  std::round(area.x + leftPadding * m.advance), baseline, bar.x, right,
                                                  color, clip);
            !drawn)
        {
            return drawn;
        }

        // The × of the active tab and the one under the pointer, or the ●.
        ui::Rect close = closeRect(i);
        bool overClose = isHovered && hover.close;
        if (overClose)
        {
            list.addRect(close.x, close.y, close.width, close.height, theme.border,
                         static_cast<uint8_t>(std::round(3.0f * displayScale())), clip);
        }
        const char* mark = overClose ? "×" : tab.modified ? "●" : isActive || isHovered ? "×" : "";
        if (Result<void> drawn = painter.drawLine(list, mark, m, titleTabWidth,
                                                  close.x + (close.width - m.advance) / 2.0f, baseline, bar.x, right,
                                                  color, clip);
            !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
