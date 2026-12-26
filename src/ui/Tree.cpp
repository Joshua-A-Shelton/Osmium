#include "ui/Tree.h"

#include <algorithm>
#include <optional>
#include <ranges>
#include <utility>

namespace osmium::ui {

namespace {

Result<void> drawWidget(Widget& widget, render::DrawList& list)
{
    if (Result<void> drawn = widget.draw(list); !drawn)
    {
        return drawn;
    }
    for (const std::unique_ptr<Widget>& child : widget.children())
    {
        if (Result<void> drawn = drawWidget(*child, list); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

Widget* deepestAt(Widget& widget, float x, float y)
{
    if (!widget.bounds().contains(x, y))
    {
        return nullptr;
    }
    // Later children are drawn on top, so they're looked at first.
    for (const std::unique_ptr<Widget>& child : std::views::reverse(widget.children()))
    {
        if (Widget* found = deepestAt(*child, x, y))
        {
            return found;
        }
    }
    return &widget;
}

void tellDragMovedBelow(Widget& widget, const Drag* drag, float x, float y)
{
    widget.dragMoved(drag, x, y);
    for (const std::unique_ptr<Widget>& child : widget.children())
    {
        tellDragMovedBelow(*child, drag, x, y);
    }
}

bool isInside(const Widget* widget, const Widget& top)
{
    while (widget && widget != &top)
    {
        widget = widget->parent();
    }
    return widget != nullptr;
}

} // namespace

Tree::Tree(std::unique_ptr<Widget> root, float displayScale) : rootWidget(std::move(root)), scale(displayScale)
{
    rootWidget->setTree(this);
}

Tree::~Tree()
{
    for (const Overlay& overlay : overlays)
    {
        overlay.widget->setTree(nullptr);
    }
    rootWidget->setTree(nullptr);
}

void Tree::setSize(float newWidth, float newHeight)
{
    if (newWidth != width || newHeight != height)
    {
        width = newWidth;
        height = newHeight;
        requestLayout();
    }
}

void Tree::setDisplayScale(float newScale)
{
    if (newScale != scale)
    {
        scale = newScale;
        rootWidget->setTree(this); // tells every widget
        for (const Overlay& overlay : overlays)
        {
            overlay.widget->setTree(this);
        }
        requestLayout();
    }
}

void Tree::updateLayout()
{
    if (layoutNeeded)
    {
        layoutNeeded = false;
        Rect window{0, 0, width, height};
        Widget::place(*rootWidget, window);
        for (const Overlay& overlay : overlays)
        {
            Widget::place(*overlay.widget, overlay.widget->overlayRect(window));
        }
    }
}

Result<void> Tree::draw(render::DrawList& list)
{
    closedOverlays.clear();
    updateLayout();
    redrawNeeded = false;
    Result<void> drawn = drawWidget(*rootWidget, list);
    for (size_t i = 0; drawn && i < overlays.size(); ++i)
    {
        drawn = drawWidget(*overlays[i].widget, list);
    }
    if (drawn && shownDrag())
    {
        drawn = shownDrag()->draw(list, pointerX, pointerY, {0, 0, width, height}, dropTarget().place);
    }
    return drawn;
}

void Tree::addOverlay(std::unique_ptr<Widget> widget)
{
    Widget& added = *widget;
    overlays.push_back({std::move(widget), focused});
    added.setTree(this);
    requestLayout();
}

void Tree::closeOverlay(Widget& widget)
{
    auto found = std::ranges::find_if(overlays, [&](const Overlay& o) { return o.widget.get() == &widget; });
    if (found == overlays.end())
    {
        return;
    }
    Overlay closing = std::move(*found);
    overlays.erase(found);
    // An overlay opened from this one goes back to where this one would.
    for (Overlay& other : overlays)
    {
        if (isInside(other.focusBefore, widget))
        {
            other.focusBefore = closing.focusBefore;
        }
    }
    if (isInside(focused, widget))
    {
        setFocus(closing.focusBefore);
    }
    widget.setTree(nullptr); // forgets the pointers to it
    closedOverlays.push_back(std::move(closing.widget));
    requestLayout();
}

void Tree::setFocus(Widget* widget)
{
    if (widget != focused)
    {
        focused = widget;
        requestRedraw(); // it may look different with the focus
        if (focused)
        {
            focused->focusGained();
        }
    }
}

void Tree::setFocusBelowOverlays(Widget* widget)
{
    auto inOverlay = [&](const Widget* w) {
        return std::ranges::any_of(overlays, [&](const Overlay& o) { return isInside(w, *o.widget); });
    };
    for (Overlay& overlay : overlays)
    {
        if (!inOverlay(overlay.focusBefore))
        {
            overlay.focusBefore = widget;
        }
    }
    if (!inOverlay(focused))
    {
        setFocus(widget);
    }
}

void Tree::forget(Widget& widget)
{
    if (focused == &widget)
    {
        focused = nullptr;
    }
    for (Overlay& overlay : overlays)
    {
        if (overlay.focusBefore == &widget)
        {
            overlay.focusBefore = nullptr;
        }
    }
    if (captured == &widget)
    {
        captured = nullptr;
    }
    if (hovered == &widget)
    {
        hovered = nullptr;
    }
    if (handling == &widget)
    {
        handling = nullptr;
    }
}

Widget* Tree::widgetAt(float x, float y) const
{
    for (const Overlay& overlay : std::views::reverse(overlays))
    {
        if (Widget* found = deepestAt(*overlay.widget, x, y))
        {
            return found;
        }
    }
    return deepestAt(*rootWidget, x, y);
}

Tree::Sent Tree::sendUp(Widget* target, const platform::Event& event)
{
    for (Widget* widget = target; widget; widget = widget->parent())
    {
        handling = widget;
        bool handled = widget->handleEvent(event);
        bool removed = handling != widget;
        handling = nullptr;
        if (removed)
        {
            // It may be gone, so there's no asking it for its parent. It did
            // something, so the event counts as handled.
            return {true, nullptr};
        }
        if (handled)
        {
            return {true, widget};
        }
    }
    return {};
}

bool Tree::dispatch(const platform::Event& event)
{
    using platform::EventType;
    updateLayout();
    if (drag && dispatchDragging(event))
    {
        return true;
    }
    switch (event.type)
    {
    case EventType::KeyDown:
    case EventType::KeyUp:
    case EventType::TextInput:
        return sendUp(focused ? focused : rootWidget.get(), event).handled;
    case EventType::MouseDown:
    case EventType::MouseUp:
    case EventType::MouseMoved:
        pointerX = event.x;
        pointerY = event.y;
        setHovered(widgetAt(pointerX, pointerY));
        return dispatchMouse(event);
    case EventType::Wheel:
        return sendUp(widgetAt(pointerX, pointerY), event).handled;
    case EventType::MouseLeft:
        pointerX = pointerY = -1;
        setHovered(nullptr);
        return false;
    default:
        return false;
    }
}

void Tree::modifiersChanged(const platform::Modifiers& modifiers)
{
    if (captured || shownDrag() || !Rect{0, 0, width, height}.contains(pointerX, pointerY))
    {
        return;
    }
    platform::Event event{platform::EventType::MouseMoved};
    event.x = pointerX;
    event.y = pointerY;
    event.modifiers = modifiers;
    dispatch(event);
}

void Tree::pointerRested()
{
    updateLayout();
    Widget* widget = captured || shownDrag() ? nullptr : widgetAt(pointerX, pointerY);
    if (widget)
    {
        widget->pointerRested(pointerX, pointerY);
    }
}

// --- Dragging ---------------------------------------------------------------------

void Tree::startDrag(std::unique_ptr<Drag> started)
{
    if (captured) // a button is held
    {
        drag = std::move(started);
        captured = nullptr;
        setHovered(nullptr);
        if (onDragLeaves && leavesAtOnce(*drag))
        {
            letDragLeave();
        }
        else
        {
            tellDragMoved();
        }
        requestRedraw();
    }
}

void Tree::letDragLeave()
{
    std::unique_ptr<Drag> leaving = std::move(drag);
    tellDragMoved();
    onDragLeaves(std::move(leaving));
}

void Tree::tellDragMoved()
{
    tellDragMovedBelow(*rootWidget, shownDrag(), pointerX, pointerY);
    for (const Overlay& overlay : overlays)
    {
        tellDragMovedBelow(*overlay.widget, shownDrag(), pointerX, pointerY);
    }
}

void Tree::cancelDrag()
{
    if (drag)
    {
        drag.reset();
        tellDragMoved();
        requestRedraw();
    }
}

Tree::Target Tree::dropTarget() const
{
    for (Widget* widget = widgetAt(pointerX, pointerY); widget; widget = widget->parent())
    {
        if (std::optional<DropPlace> place = widget->dropPlace(*shownDrag(), pointerX, pointerY))
        {
            return {widget, place};
        }
    }
    return {};
}

bool Tree::visit(const Drag& from, float x, float y)
{
    cancelDrag();
    updateLayout();
    visitor = &from;
    pointerX = x;
    pointerY = y;
    tellDragMoved();
    requestRedraw();
    return dropTarget().widget != nullptr;
}

void Tree::endVisit()
{
    if (visitor)
    {
        visitor = nullptr;
        tellDragMoved();
        requestRedraw();
    }
}

bool Tree::dropVisitor()
{
    if (!visitor)
    {
        return false;
    }
    updateLayout();
    Target target = dropTarget();
    const Drag& dropped = *visitor;
    endVisit();
    if (target.widget)
    {
        target.widget->drop(dropped, pointerX, pointerY);
    }
    return target.widget != nullptr;
}

bool Tree::dispatchDragging(const platform::Event& event)
{
    using platform::EventType;
    switch (event.type)
    {
    case EventType::MouseMoved:
        pointerX = event.x;
        pointerY = event.y;
        if (onDragLeaves && !Rect{0, 0, width, height}.contains(pointerX, pointerY))
        {
            letDragLeave();
        }
        else
        {
            tellDragMoved();
        }
        requestRedraw();
        return true;
    case EventType::MouseUp:
        if (event.button == captureButton)
        {
            pointerX = event.x;
            pointerY = event.y;
            Target target = dropTarget();
            // Over before the drop, which may change anything.
            std::unique_ptr<Drag> dropped = std::move(drag);
            tellDragMoved();
            requestRedraw();
            if (target.widget)
            {
                target.widget->drop(*dropped, pointerX, pointerY);
            }
            else if (onDropOutside && !Rect{0, 0, width, height}.contains(pointerX, pointerY))
            {
                onDropOutside(*dropped);
            }
        }
        return true;
    case EventType::KeyDown:
        if (event.key == platform::Key::Escape)
        {
            cancelDrag();
        }
        return true;
    case EventType::MouseDown:
    case EventType::KeyUp:
    case EventType::TextInput:
        return true;
    default:
        return false; // the wheel still scrolls what's under the pointer
    }
}

void Tree::setHovered(Widget* widget)
{
    if (widget != hovered)
    {
        Widget* left = std::exchange(hovered, widget);
        if (left)
        {
            left->pointerLeft();
        }
    }
}

bool Tree::dispatchMouse(const platform::Event& event)
{
    using platform::EventType;
    if (captured)
    {
        Widget* target = captured;
        if (event.type == EventType::MouseUp && event.button == captureButton)
        {
            captured = nullptr;
        }
        target->handleEvent(event);
        return true;
    }
    if (event.type == EventType::MouseDown && !overlays.empty())
    {
        Widget& top = *overlays.back().widget;
        if (!top.bounds().contains(event.x, event.y) && top.pressedOutside())
        {
            return true;
        }
        updateLayout(); // it may have closed
    }
    Widget* target = widgetAt(event.x, event.y);
    if (event.type != EventType::MouseDown)
    {
        return sendUp(target, event).handled;
    }
    // A click gives the focus to the nearest widget that takes it.
    for (Widget* widget = target; widget; widget = widget->parent())
    {
        if (widget->takesFocus())
        {
            setFocus(widget);
            break;
        }
    }
    Sent sent = sendUp(target, event);
    captured = sent.by;
    captureButton = event.button;
    return sent.handled;
}

bool Tree::runCommand(std::string_view name)
{
    updateLayout(); // Page Down needs the view's height
    for (Widget* widget = focused ? focused : rootWidget.get(); widget;)
    {
        // Looked up first: a widget that carries it out may be gone after.
        Widget* parent = widget->parent();
        if (widget->runCommand(name))
        {
            return true;
        }
        widget = parent;
    }
    return false;
}

std::vector<std::string_view> Tree::keyContexts() const
{
    std::vector<std::string_view> contexts;
    for (const Widget* widget = focused; widget; widget = widget->parent())
    {
        if (std::string_view context = widget->keyContext(); !context.empty())
        {
            contexts.push_back(context);
        }
    }
    return contexts;
}

platform::PointerShape Tree::pointerShape() const
{
    if (shownDrag())
    {
        return platform::PointerShape::Arrow;
    }
    Widget* widget = captured ? captured : widgetAt(pointerX, pointerY);
    return widget ? widget->pointerShape(pointerX, pointerY) : platform::PointerShape::Arrow;
}

} // namespace osmium::ui
