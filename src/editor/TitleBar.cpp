#include "editor/TitleBar.h"

#include "editor/Document.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
constexpr float titlePadding = 1.2f;           // columns, on both sides of a menu's title
constexpr std::string_view foldedTitle = "≡";

} // namespace

// --- MenuBar ----------------------------------------------------------------------

MenuBar::MenuBar(TextPainter& textPainter, const BarColors& barColors, TitleBarStyle barStyle)
    : painter(textPainter), colors(barColors), style(barStyle)
{
}

LineMetrics MenuBar::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

void MenuBar::setOpen(std::optional<size_t> menu)
{
    open = menu;
    requestRedraw();
}

size_t MenuBar::count() const
{
    return folded ? 1 : menus().size();
}

std::string_view MenuBar::titleOf(size_t menu) const
{
    return folded ? foldedTitle : menus()[menu].title;
}

float MenuBar::width(bool isFolded) const
{
    LineMetrics m = metrics();
    float width = 0;
    for (size_t i = 0; i < (isFolded ? 1 : menus().size()); ++i)
    {
        width += 2.0f * titlePadding * m.advance + painter.width(isFolded ? foldedTitle : menus()[i].title, m);
    }
    return std::ceil(width);
}

void MenuBar::layout()
{
    folded = bounds().width < width(false);
}

ui::Rect MenuBar::titleRect(size_t menu) const
{
    LineMetrics m = metrics();
    float x = bounds().x;
    float titleWidth = 0;
    for (size_t i = 0; i <= menu; ++i)
    {
        x += titleWidth;
        titleWidth = 2.0f * titlePadding * m.advance + painter.width(titleOf(i), m);
    }
    return {std::round(x), bounds().y, std::round(titleWidth), bounds().height};
}

std::optional<size_t> MenuBar::titleAt(float x, float y) const
{
    for (size_t i = 0; i < count(); ++i)
    {
        if (titleRect(i).contains(x, y))
        {
            return i;
        }
    }
    return std::nullopt;
}

void MenuBar::setHover(std::optional<size_t> menu)
{
    if (menu != hover)
    {
        hover = menu;
        requestRedraw();
    }
}

void MenuBar::pointerLeft()
{
    setHover(std::nullopt);
}

bool MenuBar::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    std::optional<size_t> at = titleAt(event.x, event.y);
    switch (event.type)
    {
    case EventType::MouseDown:
        if (at && event.button == platform::MouseButton::Left && onOpen)
        {
            onOpen(*at);
        }
        return at.has_value();
    case EventType::MouseMoved:
        setHover(at);
        if (at && open && at != open && onOpen)
        {
            onOpen(*at);
        }
        return true;
    default:
        return false;
    }
}

Result<void> MenuBar::draw(render::DrawList& list)
{
    LineMetrics m = metrics();
    uint16_t clip = list.addClip(bounds().x, bounds().y, bounds().width, bounds().height);
    for (size_t i = 0; i < count(); ++i)
    {
        ui::Rect area = titleRect(i);
        if (open == i || hover == i)
        {
            render::Color back = colors.hover();
            back.a *= open == i ? 2.0f : 1.0f;
            list.addRect(area.x, area.y, area.width, area.height, back, 0, clip);
        }
        if (Result<void> drawn = painter.drawLine(list, titleOf(i), m, tabWidth,
                                                  std::round(area.x + titlePadding * m.advance), area.y + m.baseline,
                                                  bounds().x, bounds().x + bounds().width, colors.text, clip);
            !drawn)
        {
            return drawn;
        }
    }
    return {};
}

// --- WindowButtons ----------------------------------------------------------------

WindowButtons::WindowButtons(TextPainter& textPainter, const Theme& windowColors, const BarColors& barColors,
                             ButtonImages& buttonImages, TitleBarStyle barStyle)
    : painter(textPainter), theme(windowColors), colors(barColors), images(buttonImages), style(barStyle)
{
}

void WindowButtons::setButtons(std::vector<WindowButton> shown)
{
    buttons = std::move(shown);
    hover.reset();
    pressed.reset();
    requestLayout();
}

void WindowButtons::setBarHeight(float height)
{
    barHeight = height;
}

void WindowButtons::setWindowFocused(bool focused)
{
    windowFocused = focused;
}

ui::Size WindowButtons::imageSize(size_t index) const
{
    ui::Size size = images.size(buttons[index]);
    float scale = std::min(displayScale(), barHeight / size.height);
    return {std::round(size.width * scale), std::round(size.height * scale)};
}

float WindowButtons::buttonWidth(size_t index) const
{
    if (!images.available())
    {
        return std::round(style.buttonWidth * displayScale());
    }
    // Ones as high as the bar are made to be side by side.
    ui::Size size = imageSize(index);
    bool fillsBar = size.height >= 0.9f * barHeight;
    return size.width + (fillsBar ? 0 : std::round(style.buttonSpacing * displayScale()));
}

ui::Size WindowButtons::naturalSize() const
{
    float width = 0;
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        width += buttonWidth(i);
    }
    return {width, 0};
}

ui::Rect WindowButtons::buttonRect(size_t index) const
{
    float x = bounds().x;
    for (size_t i = 0; i < index; ++i)
    {
        x += buttonWidth(i);
    }
    return {x, bounds().y, buttonWidth(index), bounds().height};
}

std::optional<size_t> WindowButtons::buttonAt(float x, float y) const
{
    for (size_t i = 0; bounds().contains(x, y) && i < buttons.size(); ++i)
    {
        if (buttonRect(i).contains(x, y))
        {
            return i;
        }
    }
    return std::nullopt;
}

void WindowButtons::setMaximized(bool isMaximized)
{
    if (isMaximized != maximized)
    {
        maximized = isMaximized;
        requestRedraw();
    }
}

void WindowButtons::setHover(std::optional<size_t> index)
{
    if (index != hover)
    {
        hover = index;
        requestRedraw();
    }
}

void WindowButtons::pointerLeft()
{
    setHover(std::nullopt);
}

bool WindowButtons::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    std::optional<size_t> at = buttonAt(event.x, event.y);
    switch (event.type)
    {
    case EventType::MouseDown:
        pressed = event.button == platform::MouseButton::Left ? at : std::nullopt;
        requestRedraw();
        return true;
    case EventType::MouseUp:
    {
        std::optional<size_t> released = std::exchange(pressed, std::nullopt);
        requestRedraw();
        if (released && released == at && onPress)
        {
            onPress(buttons[*at]);
        }
        return true;
    }
    case EventType::MouseMoved:
        setHover(at);
        return true;
    default:
        return false;
    }
}

Result<void> WindowButtons::draw(render::DrawList& list)
{
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        if (!images.available())
        {
            if (Result<void> drawn = drawPlain(list, i); !drawn)
            {
                return drawn;
            }
            continue;
        }
        ui::Rect area = buttonRect(i);
        ui::Size size = imageSize(i);
        ButtonImages::Look look = {.maximized = maximized,
                                   .inactive = !windowFocused,
                                   .hovered = hover == i,
                                   .pressed = pressed == i && hover == i};
        Result<void> drawn = images.draw(list, buttons[i], look,
                                         {std::round(area.x + (area.width - size.width) / 2.0f),
                                          std::round(area.y + (area.height - size.height) / 2.0f), size.width,
                                          size.height});
        if (!drawn)
        {
            return drawn;
        }
    }
    return {};
}

Result<void> WindowButtons::drawPlain(render::DrawList& list, size_t index)
{
    float scale = displayScale();
    float line = std::max(1.0f, std::round(scale));
    float size = std::round(10.0f * scale);
    ui::Rect area = buttonRect(index);
    bool isClose = buttons[index] == WindowButton::Close;
    render::Color color = colors.text;
    if (hover == index)
    {
        color = isClose ? theme.background : color;
        list.addRect(area.x, area.y, area.width, area.height, isClose ? theme.error : colors.hover());
    }
    float x = std::round(area.x + (area.width - size) / 2.0f);
    float y = std::round(area.y + (area.height - size) / 2.0f);
    auto square = [&](float left, float top, float side) {
        list.addRect(left, top, side, line, color);
        list.addRect(left, top + side - line, side, line, color);
        list.addRect(left, top + line, line, side - 2.0f * line, color);
        list.addRect(left + side - line, top + line, line, side - 2.0f * line, color);
    };
    switch (buttons[index])
    {
    case WindowButton::Minimize:
        list.addRect(x, std::round(area.y + area.height / 2.0f), size, line, color);
        break;
    case WindowButton::Maximize:
        if (maximized) // two windows, and of the one behind only what shows
        {
            float offset = 2.0f * line;
            float side = size - offset;
            square(x, y + offset, side);
            list.addRect(x + offset, y, side, line, color);
            list.addRect(x + size - line, y + line, line, side - line, color);
        }
        else
        {
            square(x, y, size);
        }
        break;
    case WindowButton::Close:
    {
        // Slanted lines, pixel by pixel: each as opaque as it's covered. (The
        // font's × has another size in each font.)
        int side = static_cast<int>(size);
        for (int row = 0; row < side; ++row)
        {
            for (int column = 0; column < side; ++column)
            {
                int toDiagonal = std::min(std::abs(row - column), std::abs(row + column - (side - 1)));
                float distance = static_cast<float>(toDiagonal) / std::numbers::sqrt2_v<float>;
                float covered = std::min(1.0f, line / 2.0f + 0.5f - distance);
                if (covered > 0.0f)
                {
                    render::Color faded = color;
                    faded.a *= covered;
                    list.addRect(x + static_cast<float>(column), y + static_cast<float>(row), 1.0f, 1.0f, faded);
                }
            }
        }
        break;
    }
    }
    return {};
}

// --- TitleBar ---------------------------------------------------------------------

TitleBar::TitleBar(TextPainter& textPainter, const Theme& windowColors, ButtonImages& images, TitleBarStyle barStyle)
    : painter(textPainter), theme(windowColors), style(barStyle), colors(),
      left(&add(std::make_unique<WindowButtons>(textPainter, windowColors, colors, images, barStyle))),
      menu(&add(std::make_unique<MenuBar>(textPainter, colors, barStyle))),
      tabs(&add(std::make_unique<TabBar>(textPainter, windowColors))),
      right(&add(std::make_unique<WindowButtons>(textPainter, windowColors, colors, images, barStyle)))
{
    tabs->setColors(&colors);
    for (WindowButtons* each : {left, right})
    {
        each->setOnPress([this](WindowButton button) {
            if (onButton)
            {
                onButton(button);
            }
        });
    }
}

void TitleBar::setButtons(const ButtonLayout& buttons)
{
    left->setButtons(buttons.left);
    right->setButtons(buttons.right);
    requestLayout();
}

LineMetrics TitleBar::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

void TitleBar::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

ui::Size TitleBar::naturalSize() const
{
    return {0, own || menuShown ? metrics().lineHeight : 0};
}

void TitleBar::layout()
{
    const ui::Rect& bar = bounds();
    left->setBarHeight(bar.height);
    right->setBarHeight(bar.height);
    float leftWidth = own ? std::min(bar.width, left->naturalSize().width) : 0;
    float rightWidth = own ? std::min(bar.width - leftWidth, right->naturalSize().width) : 0;
    float room = bar.width - leftWidth - rightWidth;
    // Some of the bar is kept free to move the window by.
    float free = own ? std::round(40.0f * displayScale()) : 0;
    float menuWidth = menuShown ? std::min(room, menu->width(room < menu->width(false) + free)) : 0;
    place(*left, {bar.x, bar.y, leftWidth, bar.height});
    place(*menu, {bar.x + leftWidth, bar.y, menuWidth, bar.height});
    float tabsWidth = std::clamp(tabs->naturalSize().width, 0.0f, std::max(0.0f, room - menuWidth - free));
    place(*tabs, {bar.x + leftWidth + menuWidth, bar.y, tabsWidth, bar.height});
    place(*right, {bar.x + bar.width - rightWidth, bar.y, rightWidth, bar.height});
}

void TitleBar::setOwn(bool isOwn)
{
    if (isOwn != own)
    {
        own = isOwn;
        requestLayout();
    }
}

void TitleBar::setMenuShown(bool shown)
{
    if (shown != menuShown)
    {
        menuShown = shown;
        requestLayout();
    }
}

void TitleBar::setTitle(std::string newTitle)
{
    if (newTitle != title)
    {
        title = std::move(newTitle);
        requestRedraw();
    }
}

void TitleBar::setMaximized(bool maximized)
{
    left->setMaximized(maximized);
    right->setMaximized(maximized);
}

void TitleBar::setWindowFocused(bool focused)
{
    windowFocused = focused;
    left->setWindowFocused(focused);
    right->setWindowFocused(focused);
    requestRedraw();
}

void TitleBar::setOnButton(std::function<void(WindowButton)> callback)
{
    onButton = std::move(callback);
}

bool TitleBar::isMoveArea(float x, float y) const
{
    return own && bounds().contains(x, y) && !left->bounds().contains(x, y) && !menu->bounds().contains(x, y) &&
           !tabs->bounds().contains(x, y) && !right->bounds().contains(x, y);
}

bool TitleBar::handleEvent(const platform::Event& event)
{
    using platform::MouseButton;
    if (event.type != platform::EventType::MouseDown || !isMoveArea(event.x, event.y))
    {
        return false;
    }
    if (event.button == MouseButton::Left && event.clicks == 2 && onButton)
    {
        onButton(WindowButton::Maximize);
    }
    else if (event.button == MouseButton::Right && onSystemMenu)
    {
        onSystemMenu(event.x, event.y);
    }
    return true;
}

std::optional<ui::DropPlace> TitleBar::dropPlace(const ui::Drag& drag, float x, float y) const
{
    return dropTarget && tabs->bounds().width > 0 ? dropTarget->dropPlace(drag, x, y) : std::nullopt;
}

void TitleBar::drop(const ui::Drag& drag, float x, float y)
{
    dropTarget->drop(drag, x, y); // which has said it could be
}

Result<void> TitleBar::draw(render::DrawList& list)
{
    colors = !own            ? BarColors{theme.panel, theme.text} // it's only the menu's row
             : windowFocused ? BarColors{theme.titleBar, theme.titleText}
                             : BarColors{theme.inactiveTitleBar, theme.inactiveTitleText};
    const ui::Rect& bar = bounds();
    list.addRect(bar.x, bar.y, bar.width, bar.height, colors.back);
    if (!own || tabs->bounds().width > 0)
    {
        return {};
    }
    // In the middle of the window, or of what's free if that's in the way.
    LineMetrics m = metrics();
    float from = menu->bounds().x + menu->bounds().width + m.advance;
    float to = right->bounds().x - m.advance;
    float width = painter.width(title, m);
    float x = bar.x + (bar.width - width) / 2.0f;
    if (x < from || x + width > to)
    {
        x = std::max(from, from + (to - from - width) / 2.0f);
    }
    uint16_t clip = list.addClip(from, bar.y, std::max(0.0f, to - from), bar.height);
    return painter.drawLine(list, title, m, tabWidth, std::round(x), bar.y + m.baseline, from, std::max(from, to),
                            colors.text, clip);
}

// --- WindowFrame ------------------------------------------------------------------

void WindowFrame::setVisible(bool visible)
{
    if (visible != isVisible)
    {
        isVisible = visible;
        requestLayout();
    }
}

float WindowFrame::thickness() const
{
    return isVisible ? std::max(1.0f, std::round(displayScale())) : 0;
}

void WindowFrame::layout()
{
    float t = thickness();
    const ui::Rect& r = bounds();
    for (const std::unique_ptr<ui::Widget>& child : children())
    {
        if (child.get() != notices)
        {
            place(*child, {r.x + t, r.y + t, std::max(0.0f, r.width - 2.0f * t), std::max(0.0f, r.height - 2.0f * t)});
        }
    }
    if (notices)
    {
        place(*notices, notices->placeIn(noticeArea->bounds()));
    }
}

Result<void> WindowFrame::draw(render::DrawList& list)
{
    float t = thickness();
    const ui::Rect& r = bounds();
    if (t > 0)
    {
        list.addRect(r.x, r.y, r.width, t, theme.border);
        list.addRect(r.x, r.y + r.height - t, r.width, t, theme.border);
        list.addRect(r.x, r.y, t, r.height, theme.border);
        list.addRect(r.x + r.width - t, r.y, t, r.height, theme.border);
    }
    return {};
}

} // namespace osmium::editor
