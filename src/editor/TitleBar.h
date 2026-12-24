#pragma once

// The bar along the top of a window (spec §10.5): the menu (in the main
// window), the title, and the buttons that minimize, maximize and close the
// window. When the system draws the title bar instead, it's a row with just
// the menu, or nothing at all.
//
// A document window has its tabs here instead of the title, as long as it
// isn't split. The PaneArea fills them in, and says where on them a dragged
// tab may land.
//
// It only reports what was clicked. Moving the window is the system's: the
// platform layer asks isMoveArea() which part of the bar does that.

#include "core/Error.h"
#include "editor/ButtonImages.h"
#include "editor/Menu.h"
#include "editor/NoticeView.h"
#include "editor/TabBar.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Drag.h"
#include "ui/Widget.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct TitleBarStyle
{
    float fontSize = 13.0f;    // in logical units: multiplied by the display scale
    float lineSpacing = 2.4f;  // the bar's height, as a multiple of the font size
    float buttonWidth = 42.0f; // in logical units, as is
    float buttonSpacing = 8.0f; // around the desktop's buttons, if they're lower than the bar
};

// The menus' titles. If there isn't room for all of them, one button that
// stands for them all.
class MenuBar : public ui::Widget
{
public:
    MenuBar(TextPainter& painter, const BarColors& colors, TitleBarStyle style);

    // Called when a title is pressed, or when the pointer moves to another
    // one while a menu is open.
    void setOnOpen(std::function<void(size_t menu)> callback)
    {
        onOpen = std::move(callback);
    }
    void setOpen(std::optional<size_t> menu); // the one that's open, or none
    // How many titles are shown: 1 if it's folded.
    size_t count() const;
    bool isFolded() const
    {
        return folded;
    }
    ui::Rect titleRect(size_t menu) const;

    float width(bool isFolded) const;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    void pointerLeft() override;

protected:
    void layout() override;

private:
    LineMetrics metrics() const;
    std::string_view titleOf(size_t menu) const;
    std::optional<size_t> titleAt(float x, float y) const;
    void setHover(std::optional<size_t> menu);

    TextPainter& painter;
    const BarColors& colors; // the TitleBar's
    TitleBarStyle style;
    std::function<void(size_t)> onOpen;
    std::optional<size_t> open;
    std::optional<size_t> hover;
    bool folded = false;
};

// The desktop's own buttons if there are any, or plain ones.
class WindowButtons : public ui::Widget
{
public:
    WindowButtons(TextPainter& painter, const Theme& theme, const BarColors& colors, ButtonImages& images,
                  TitleBarStyle style);

    void setButtons(std::vector<WindowButton> buttons);
    void setBarHeight(float height); // in pixels: the buttons' width depends on it
    void setWindowFocused(bool focused);

    void setOnPress(std::function<void(WindowButton button)> callback)
    {
        onPress = std::move(callback);
    }
    void setMaximized(bool maximized); // then the button restores the window
    ui::Rect buttonRect(size_t index) const;

    ui::Size naturalSize() const override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    void pointerLeft() override;

private:
    ui::Size imageSize(size_t index) const; // of the desktop's, in pixels
    float buttonWidth(size_t index) const;
    Result<void> drawPlain(render::DrawList& list, size_t index);
    std::optional<size_t> buttonAt(float x, float y) const;
    void setHover(std::optional<size_t> index);

    TextPainter& painter;
    const Theme& theme;
    const BarColors& colors; // the TitleBar's
    ButtonImages& images;
    TitleBarStyle style;
    std::vector<WindowButton> buttons;
    float barHeight = 0;
    std::function<void(WindowButton)> onPress;
    std::optional<size_t> hover;
    std::optional<size_t> pressed; // acts when released where pressed
    bool maximized = false;
    bool windowFocused = true;
};

class TitleBar : public ui::Widget
{
public:
    // `images`: used whenever there are any.
    TitleBar(TextPainter& painter, const Theme& theme, ButtonImages& images, TitleBarStyle style = {});

    // Also to be called when the images have changed.
    void setButtons(const ButtonLayout& buttons);

    MenuBar& menuBar()
    {
        return *menu;
    }
    void setMenuShown(bool shown); // it is unless told otherwise
    // The tabs, shown instead of the title if there are any.
    TabBar& tabBar()
    {
        return *tabs;
    }
    // Asked about tabs that are dragged over the title bar, while it has any.
    void setDropTarget(ui::Widget* target)
    {
        dropTarget = target;
    }
    // Whether it's the window's title bar, or just the menu's row.
    void setOwn(bool own);
    void setTitle(std::string title);
    void setMaximized(bool maximized);
    void setWindowFocused(bool focused); // the title is dimmed without
    void setOnButton(std::function<void(WindowButton button)> callback); // a double click counts as Maximize
    void setOnSystemMenu(std::function<void(float x, float y)> callback)
    {
        onSystemMenu = std::move(callback);
    }

    bool isMoveArea(float x, float y) const;

    ui::Size naturalSize() const override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    std::optional<ui::DropPlace> dropPlace(const ui::Drag& drag, float x, float y) const override;
    void drop(const ui::Drag& drag, float x, float y) override;

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const;

    TextPainter& painter;
    const Theme& theme;
    TitleBarStyle style;
    BarColors colors; // brought up to date before anything is drawn
    WindowButtons* left;
    MenuBar* menu;
    TabBar* tabs;
    ui::Widget* dropTarget = nullptr;
    WindowButtons* right;
    std::function<void(WindowButton)> onButton;
    std::function<void(float, float)> onSystemMenu;
    std::string title;
    bool own = true;
    bool menuShown = true;
    bool windowFocused = true;
};

// A line around the whole window, for when the system draws no border.
class WindowFrame : public ui::Widget
{
public:
    explicit WindowFrame(const Theme& colors) : theme(colors)
    {
    }
    void setVisible(bool visible);
    // A child to put at the bottom right of `area`, on top of the others.
    void setNotices(NoticeView& view, const ui::Widget& area)
    {
        notices = &view;
        noticeArea = &area;
    }
    float thickness() const; // in pixels; 0 while it's not visible
    Result<void> draw(render::DrawList& list) override;

protected:
    void layout() override;

private:
    const Theme& theme;
    NoticeView* notices = nullptr;
    const ui::Widget* noticeArea = nullptr;
    bool isVisible = false;
};

} // namespace osmium::editor
