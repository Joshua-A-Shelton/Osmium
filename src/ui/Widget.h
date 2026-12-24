#pragma once

// The base of everything on screen (spec §10.1). Widgets form a tree: each
// owns its children, has a rectangle in the window, and can draw itself
// and handle events. The tree persists between frames; Tree (Tree.h) lays
// it out and draws it when something changed, and routes events through it.
//
// All positions and sizes are in physical pixels, from the window's
// top-left, unless something says "logical": those are multiplied by the
// display scale.

#include "core/Error.h"
#include "platform/Event.h"

#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace osmium::render {
class DrawList;
}

namespace osmium::ui {

class Drag;
class Tree;

struct Size
{
    float width = 0;
    float height = 0;
};

struct Rect
{
    float x = 0;
    float y = 0;
    float width = 0;
    float height = 0;

    bool contains(float px, float py) const
    {
        return px >= x && px < x + width && py >= y && py < y + height;
    }
    bool operator==(const Rect&) const = default;
};

// Where something that's dragged would land (Drag.h).
struct DropPlace
{
    Rect rect;
    bool shownByWidget = false; // which makes room for it (see dragMoved), so nothing is to be marked
};

// How long a widget is along its Box's direction. (Across it, children
// always fill the box.)
struct Length
{
    enum class Kind
    {
        Fixed,   // `value` logical pixels
        Natural, // what the widget's naturalSize() says
        Share,   // part of what the others leave, in proportion to `value`
    };
    Kind kind = Kind::Share;
    float value = 1;

    static Length fixed(float logicalPixels)
    {
        return {Kind::Fixed, logicalPixels};
    }
    static Length natural()
    {
        return {Kind::Natural, 0};
    }
    static Length share(float weight = 1)
    {
        return {Kind::Share, weight};
    }
};

class Widget
{
public:
    Widget() = default;
    virtual ~Widget();
    Widget(const Widget&) = delete; // parents and the Tree point to it
    Widget& operator=(const Widget&) = delete;

    // --- The tree ---
    Widget* parent() const
    {
        return parentWidget;
    }
    std::span<const std::unique_ptr<Widget>> children() const
    {
        return childList;
    }
    // Adds a child after the others, and returns it for convenience.
    template <class T>
    T& add(std::unique_ptr<T> child)
    {
        T& added = *child;
        addChild(std::move(child));
        return added;
    }
    // Takes a child out and hands it over (drop it to destroy it).
    std::unique_ptr<Widget> remove(Widget& child);

    // --- Layout ---
    const Rect& bounds() const
    {
        return rect;
    }
    // Its length in the Box it's in.
    Length length() const
    {
        return boxLength;
    }
    void setLength(Length length);

    // --- Drawing ---
    // Asks for a new frame: something this widget draws has changed.
    void requestRedraw();
    // Asks for the tree to be laid out again (and redrawn): a natural size
    // has changed.
    void requestLayout();

    // --- For widgets to override ---
    // The size it would like, for Length::natural().
    virtual Size naturalSize() const
    {
        return {};
    }
    // Draws the widget itself, inside bounds(). Children are drawn after
    // it, on top.
    virtual Result<void> draw(render::DrawList& list);
    // Handles an event, or returns false to pass it to the parent. Once it
    // returns, the widget may be gone, if handling the event removed it.
    virtual bool handleEvent(const platform::Event& event);
    // Carries out a command (editor/Commands.h), or returns false if it
    // isn't one of this widget's: then its parent is asked.
    virtual bool runCommand(std::string_view name);
    // The name shortcuts can use to apply only in this widget, or "".
    virtual std::string_view keyContext() const
    {
        return {};
    }
    // The pointer was over this widget and isn't any more (it's elsewhere,
    // over a child, or outside the window): the end of a hover highlight.
    virtual void pointerLeft()
    {
    }
    // The pointer has been here for a moment without moving.
    virtual void pointerRested([[maybe_unused]] float x, [[maybe_unused]] float y)
    {
    }
    // For a widget shown as an overlay (Tree::showOverlay): where it goes,
    // given the whole window.
    virtual Rect overlayRect(const Rect& window) const
    {
        return window;
    }
    // A mouse button was pressed outside this overlay, the topmost one: a
    // popup closes itself. True to keep the press from what's below.
    virtual bool pressedOutside()
    {
        return false;
    }
    // Whether it can have the keyboard focus. A click gives it the focus.
    virtual bool takesFocus() const
    {
        return false;
    }
    // It has just been given the focus (by a click or Tree::setFocus).
    virtual void focusGained()
    {
    }
    // Where this would land if it were dropped here, to be marked; nothing if
    // it can't be, and then the parent is asked.
    virtual std::optional<DropPlace> dropPlace([[maybe_unused]] const Drag& drag, [[maybe_unused]] float x,
                                               [[maybe_unused]] float y) const
    {
        return std::nullopt;
    }
    // Something is being dragged, and the pointer is here now, wherever in
    // the window or outside it that is. Every widget is told, as the one it
    // came from may look different meanwhile. Null when it's over, just
    // before drop() if it was dropped. Mustn't add or remove widgets.
    virtual void dragMoved([[maybe_unused]] const Drag* drag, [[maybe_unused]] float x, [[maybe_unused]] float y)
    {
    }
    // It has been dropped here, where dropPlace() said it could be.
    virtual void drop([[maybe_unused]] const Drag& drag, [[maybe_unused]] float x, [[maybe_unused]] float y)
    {
    }
    virtual platform::PointerShape pointerShape([[maybe_unused]] float x, [[maybe_unused]] float y) const
    {
        return platform::PointerShape::Arrow;
    }

protected:
    // Places the children inside bounds(), which has just been set. Unless
    // overridden, each child fills the widget.
    virtual void layout();
    // The display scale is known (on joining a Tree) or has changed.
    virtual void displayScaleChanged()
    {
    }

    // From handleEvent, with a mouse button held: starts dragging something
    // (Drag.h). The widget gets no more of the mouse until it's over.
    void startDrag(std::unique_ptr<Drag> drag);

    float displayScale() const; // 1 outside a Tree
    bool hasFocus() const;
    static void place(Widget& child, const Rect& where);

private:
    friend class Tree;

    void addChild(std::unique_ptr<Widget> child);
    void setTree(Tree* newTree); // for it and everything below

    Widget* parentWidget = nullptr;
    Tree* tree = nullptr;
    std::vector<std::unique_ptr<Widget>> childList;
    Rect rect;
    Length boxLength;
};

} // namespace osmium::ui
