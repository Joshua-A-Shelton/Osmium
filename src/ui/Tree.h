#pragma once

// A window's widget tree: owns the root widget, lays the tree out and
// draws it when something changed, and routes events (spec §10.1).
//
// Events go to a target first, then up through its parents until one
// handles them:
// - keys and typed text: to the widget with the keyboard focus;
// - the mouse: to the widget under the pointer. The one that handles a
//   button press then gets every mouse event until the button is released,
//   wherever the pointer goes, so drags can leave the widget.
//
// While something is dragged (Drag.h), the Tree keeps the mouse and the
// keyboard to itself: widgets are only asked where it could land. A drag can
// go on in other windows; then the app passes it from Tree to Tree.
//
// Above the root's widgets there can be overlays: popups such as the
// command palette. Each is a small tree of its own: events go up to it and
// no further.

#include "ui/Drag.h"
#include "ui/Widget.h"

#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace osmium::ui {

class Tree
{
public:
    explicit Tree(std::unique_ptr<Widget> root, float displayScale = 1);
    ~Tree();
    Tree(const Tree&) = delete;
    Tree& operator=(const Tree&) = delete;

    Widget& root()
    {
        return *rootWidget;
    }

    void setSize(float width, float height); // the window's, in physical pixels
    void setDisplayScale(float scale);
    float displayScale() const
    {
        return scale;
    }

    // --- Drawing ---
    void requestRedraw()
    {
        redrawNeeded = true;
    }
    void requestLayout()
    {
        layoutNeeded = true;
        redrawNeeded = true;
    }
    bool needsRedraw() const
    {
        return redrawNeeded;
    }
    // Lays out the tree if that's needed. draw() and dispatch() do it
    // themselves; call it to use a widget's bounds() before then.
    void updateLayout();
    // Draws the whole tree, parents before children.
    Result<void> draw(render::DrawList& list);

    // --- Overlays ---
    // Shows a widget on top of everything so far, at its overlayRect().
    // Give it (or a widget in it) the focus with setFocus if it's to have
    // the keyboard.
    template <class T>
    T& showOverlay(std::unique_ptr<T> widget)
    {
        T& shown = *widget;
        addOverlay(std::move(widget));
        return shown;
    }
    // Takes an overlay away. If the focus was in it, it goes back to the
    // widget that had it when the overlay was shown. An overlay may close
    // itself while handling an event: it's destroyed only at the next
    // draw(). Does nothing if it's not shown.
    void closeOverlay(Widget& widget);
    bool hasOverlays() const
    {
        return !overlays.empty();
    }

    // --- Events ---
    // Routes an input event; false if no widget handled it (or it isn't
    // one: window events are the caller's).
    bool dispatch(const platform::Event& event);
    // Ctrl, say, was pressed or released while the pointer stays: tells the
    // widget under it, as a move to where it is.
    void modifiersChanged(const platform::Modifiers& modifiers);
    // Tells the widget under the pointer that it has stayed where it is.
    void pointerRested();
    // The keyboard focus; null for none, and then keys go to the root.
    void setFocus(Widget* widget);
    // The same below any overlays: if one has the focus now, it keeps it,
    // and the widget gets it when they close.
    void setFocusBelowOverlays(Widget* widget);
    Widget* focus() const
    {
        return focused;
    }
    // Asks the focused widget to carry out a command, then its parents;
    // false if none does.
    bool runCommand(std::string_view name);
    // The key contexts around the focus, the nearest first.
    std::vector<std::string_view> keyContexts() const;
    // Whether something is being dragged. It ends when the button is
    // released, or without a drop: by Escape or cancelDrag().
    bool isDragging() const
    {
        return shownDrag() != nullptr;
    }
    void cancelDrag();
    // Called when something is dropped outside the window.
    void setOnDropOutside(std::function<void(const Drag& drag)> callback)
    {
        onDropOutside = std::move(callback);
    }
    // Called with a drag that leaves the window, which is the app's from then
    // on: it's over as far as this Tree goes. Without this, it stays here. One
    // for which `atOnce` says so leaves as soon as it starts.
    void setOnDragLeaves(std::function<void(std::unique_ptr<Drag> drag)> callback,
                         std::function<bool(const Drag& drag)> atOnce)
    {
        onDragLeaves = std::move(callback);
        leavesAtOnce = std::move(atOnce);
    }
    // For one that isn't this Tree's own: it's over this window, here. Whether
    // it could be dropped. It must stay alive until one of the next two.
    bool visit(const Drag& drag, float x, float y);
    void endVisit();
    bool dropVisitor(); // where it was last; whether something took it
    float lastPointerX() const // as of the last mouse event
    {
        return pointerX;
    }
    float lastPointerY() const
    {
        return pointerY;
    }
    // The look the pointer should have where it is now.
    platform::PointerShape pointerShape() const;

private:
    friend class Widget;

    struct Overlay
    {
        std::unique_ptr<Widget> widget;
        Widget* focusBefore = nullptr; // had the focus when this was shown
    };
    void addOverlay(std::unique_ptr<Widget> widget);

    Widget* widgetAt(float x, float y) const; // the deepest there, or null
    struct Sent
    {
        bool handled = false;
        Widget* by = nullptr; // null if handling it removed the widget
    };
    Sent sendUp(Widget* target, const platform::Event& event);
    bool dispatchMouse(const platform::Event& event);
    void startDrag(std::unique_ptr<Drag> started);
    bool dispatchDragging(const platform::Event& event); // false if it's not the drag's
    const Drag* shownDrag() const
    {
        return drag ? drag.get() : visitor;
    }
    void letDragLeave();
    void tellDragMoved(); // to every widget; or that it's over
    // The widget it would land on if dropped now, and where. Asked again
    // each time, as what's under the pointer may change without it moving.
    struct Target
    {
        Widget* widget = nullptr;
        std::optional<DropPlace> place;
    };
    Target dropTarget() const;
    void setHovered(Widget* widget);
    // `widget` and everything below it is leaving the tree: drop any
    // pointers to it. (Called for each widget on its way out.)
    void forget(Widget& widget);

    std::unique_ptr<Widget> rootWidget;
    std::vector<Overlay> overlays;                       // the topmost last
    std::vector<std::unique_ptr<Widget>> closedOverlays; // until the next draw()
    float width = 0;
    float height = 0;
    float scale = 1;
    bool layoutNeeded = true;
    bool redrawNeeded = true; // the first frame

    Widget* focused = nullptr;
    Widget* captured = nullptr; // gets the mouse until captureButton is released
    platform::MouseButton captureButton = platform::MouseButton::None;
    Widget* hovered = nullptr;  // under the pointer, as of the last mouse event
    Widget* handling = nullptr; // whose handleEvent is running; null once it's removed
    std::unique_ptr<Drag> drag; // until captureButton is released
    const Drag* visitor = nullptr; // a drag that isn't ours; never both
    std::function<void(std::unique_ptr<Drag>)> onDragLeaves;
    std::function<bool(const Drag&)> leavesAtOnce;
    std::function<void(const Drag&)> onDropOutside;
    float pointerX = -1;        // the last known pointer position
    float pointerY = -1;
};

} // namespace osmium::ui
