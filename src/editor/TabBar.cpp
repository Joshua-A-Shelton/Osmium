#include "editor/TabBar.h"

#include "editor/Document.h"
#include "editor/TabDrag.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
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
constexpr float slideTime = 0.035f; // seconds in which a tab goes about two thirds of its way aside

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
    bool moved = newActive != activeId || newTabs.size() != tabs.size();
    // Tabs that are being moved aside go on from where they are.
    std::vector<std::pair<uint64_t, float>> places;
    if (std::ranges::any_of(offsets, [](float offset) { return offset != 0; }))
    {
        for (size_t i = 0; i < tabs.size(); ++i)
        {
            places.emplace_back(tabs[i].id, tabRect(i).x + offsets[i]);
        }
    }
    tabs = std::move(newTabs);
    offsets.assign(tabs.size(), 0);
    activeId = newActive;
    clampScroll();
    if (moved)
    {
        revealActive();
    }
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        auto was = std::ranges::find(places, tabs[i].id, &std::pair<uint64_t, float>::first);
        if (was != places.end())
        {
            offsets[i] = was->second - tabRect(i).x;
        }
    }
    requestLayout(); // its natural size may be another one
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
    shownWidth = 0; // the tabs have another size now
}

LineMetrics TabBar::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

ui::Size TabBar::naturalSize() const
{
    return {totalWidth() + guestWidth(), tabs.empty() ? 0 : metrics().lineHeight};
}

void TabBar::layout()
{
    clampScroll();
    // Not each time: the wheel may have scrolled it out of view.
    if (bounds().width != shownWidth)
    {
        shownWidth = bounds().width;
        revealActive();
    }
}

float TabBar::tabWidth(const Tab& tab) const
{
    LineMetrics m = metrics();
    float around = (leftPadding + closeGap + closeColumns + rightPadding) * m.advance;
    return std::round(painter.width(tab.title, m) + around);
}

ui::Rect TabBar::tabRect(size_t index) const
{
    float x = bounds().x - scroll;
    for (size_t i = 0; i < index; ++i)
    {
        x += tabWidth(tabs[i]);
    }
    return {x, bounds().y, tabWidth(tabs[index]), bounds().height};
}

ui::Rect TabBar::closeRect(const ui::Rect& tab) const
{
    float advance = metrics().advance;
    float size = std::round(closeColumns * advance);
    return {std::round(tab.x + tab.width - rightPadding * advance - size),
            std::round(tab.y + (tab.height - size) / 2.0f), size, size};
}

// --- Dragging ---------------------------------------------------------------------

float TabBar::insideBar(const Tab& tab, float left) const
{
    return std::round(std::max(bounds().x, std::min(left, bounds().x + bounds().width - tabWidth(tab))));
}

size_t TabBar::dropIndex(const Tab& tab, float left) const
{
    // The others, as they'd be without it. It goes after those whose middle
    // is left of its left end. So two tabs change places when the front end of
    // the dragged one passes the middle of the other, whichever way it goes.
    left = insideBar(tab, left);
    float x = bounds().x - scroll;
    size_t index = 0;
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        if (tabs[i].id == tab.id)
        {
            continue;
        }
        float width = tabWidth(tabs[i]);
        if (left < x + width / 2)
        {
            break;
        }
        x += width;
        index = i + 1;
    }
    return index;
}

void TabBar::setDragged(std::optional<Dragged> tab)
{
    if (tab == dragged)
    {
        return;
    }
    if (dragged && !tab)
    {
        // It slides to its place from where it was let go.
        auto found = std::ranges::find(tabs, dragged->tab.id, &Tab::id);
        if (found != tabs.end())
        {
            size_t index = static_cast<size_t>(found - tabs.begin());
            offsets[index] = dragged->over ? insideBar(dragged->tab, dragged->left) - tabRect(index).x : 0;
        }
    }
    float guestBefore = guestWidth();
    dragged = std::move(tab);
    if (guestWidth() != guestBefore)
    {
        requestLayout(); // in a title bar, the row is just as wide as it has to be
    }
    requestRedraw();
}

void TabBar::slide()
{
    using namespace std::chrono;
    steady_clock::time_point now = steady_clock::now();
    float seconds = duration<float>(now - slidAt.value_or(now)).count();
    float part = 1.0f - std::exp(-seconds / slideTime);

    size_t gap = dragged && dragged->over ? dropIndex(dragged->tab, dragged->left) : SIZE_MAX;
    float x = bounds().x - scroll;
    bool sliding = false;
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        if (i == gap)
        {
            x += tabWidth(dragged->tab);
        }
        if (dragged && dragged->tab.id == tabs[i].id)
        {
            continue; // not in the row for now
        }
        float target = x - tabRect(i).x;
        offsets[i] += (target - offsets[i]) * part;
        if (std::abs(target - offsets[i]) < 0.5f)
        {
            offsets[i] = target;
        }
        sliding = sliding || offsets[i] != target;
        x += tabWidth(tabs[i]);
    }
    slidAt = sliding ? std::optional(now) : std::nullopt;
    if (sliding)
    {
        requestRedraw();
    }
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
            return {tabs[i].id, closeRect(tabRect(i)).contains(x, y)};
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

float TabBar::totalWidth() const
{
    float total = 0;
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        total += tabWidth(tabs[i]);
    }
    return total;
}

float TabBar::guestWidth() const
{
    bool isGuest = dragged && dragged->over && !std::ranges::contains(tabs, dragged->tab.id, &Tab::id);
    return isGuest ? tabWidth(dragged->tab) : 0;
}

void TabBar::clampScroll()
{
    scroll = std::round(std::clamp(scroll, 0.0f, std::max(0.0f, totalWidth() - bounds().width)));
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
            size_t index = static_cast<size_t>(std::ranges::find(tabs, hit.id, &Tab::id) - tabs.begin());
            grab = {hit.id, event.x, event.y, event.x - tabRect(index).x};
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
            Grab grabbed = *std::exchange(grab, std::nullopt);
            auto tab = std::ranges::find(tabs, grabbed.id, &Tab::id);
            if (tab != tabs.end())
            {
                startDrag(std::make_unique<TabDrag>(*tab, grabbed.fromLeft, painter, theme, metrics(), displayScale()));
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
    slide();
    const ui::Rect& bar = bounds();
    list.addRect(bar.x, bar.y, bar.width, bar.height, ownColors ? ownColors->back : theme.panel);
    uint16_t clip = list.addClip(bar.x, bar.y, bar.width, bar.height);
    bool draggedHere = dragged && dragged->over;
    for (size_t i = 0; i < tabs.size(); ++i)
    {
        ui::Rect area = tabRect(i);
        area.x = std::round(area.x + offsets[i]);
        bool isDragged = dragged && dragged->tab.id == tabs[i].id;
        if (isDragged || area.x >= bar.x + bar.width || area.x + area.width <= bar.x)
        {
            continue;
        }
        // One that's dragged here from elsewhere is about to be the active one.
        bool isActive = tabs[i].id == activeId && !draggedHere;
        if (Result<void> drawn = drawTab(list, tabs[i], area, isActive, clip); !drawn)
        {
            return drawn;
        }
    }
    if (draggedHere)
    {
        const Tab& tab = dragged->tab;
        return drawTab(list, tab, {insideBar(tab, dragged->left), bar.y, tabWidth(tab), bar.height}, true, clip);
    }
    return {};
}

Result<void> TabBar::drawTab(render::DrawList& list, const Tab& tab, const ui::Rect& area, bool isActive,
                             uint16_t clip)
{
    LineMetrics m = metrics();
    float left = bounds().x;
    float right = bounds().x + bounds().width;
    bool isHovered = tab.id == hover.id;
    if (isActive || isHovered)
    {
        render::Color back = isActive ? theme.background : ownColors ? ownColors->hover() : theme.hover;
        list.addRect(area.x, area.y, area.width, area.height, back, 0, clip);
    }
    if (isActive)
    {
        list.addRect(area.x, area.y, area.width, std::max(1.0f, std::round(2.0f * displayScale())),
                     paneFocused ? theme.accent : theme.faintText, 0, clip);
    }
    render::Color color = isActive ? theme.text : ownColors ? ownColors->text : theme.mutedText;
    float baseline = area.y + m.baseline;
    if (Result<void> drawn =
            painter.drawLine(list, tab.title, m, titleTabWidth, std::round(area.x + leftPadding * m.advance), baseline,
                             left, right, color, clip);
        !drawn)
    {
        return drawn;
    }

    // The × of the active tab and the one under the pointer, or the ●.
    ui::Rect close = closeRect(area);
    bool overClose = isHovered && hover.close;
    if (overClose)
    {
        list.addRect(close.x, close.y, close.width, close.height, theme.border,
                     static_cast<uint8_t>(std::round(3.0f * displayScale())), clip);
    }
    const char* mark = overClose ? "×" : tab.modified ? "●" : isActive || isHovered ? "×" : "";
    return painter.drawLine(list, mark, m, titleTabWidth, close.x + (close.width - painter.width(mark, m)) / 2.0f, baseline, left,
                            right, color, clip);
}

} // namespace osmium::editor
