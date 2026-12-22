#include "ui/Widget.h"

#include "ui/Drag.h"
#include "ui/Tree.h"

#include <algorithm>

namespace osmium::ui {

Widget::~Widget() = default;

void Widget::addChild(std::unique_ptr<Widget> child)
{
    child->parentWidget = this;
    Widget& added = *child;
    childList.push_back(std::move(child));
    added.setTree(tree);
    requestLayout();
}

std::unique_ptr<Widget> Widget::remove(Widget& child)
{
    auto found = std::find_if(childList.begin(), childList.end(), [&](const auto& c) { return c.get() == &child; });
    if (found == childList.end())
    {
        return nullptr;
    }
    std::unique_ptr<Widget> taken = std::move(*found);
    childList.erase(found);
    taken->setTree(nullptr);
    taken->parentWidget = nullptr;
    requestLayout();
    return taken;
}

void Widget::setTree(Tree* newTree)
{
    if (tree && tree != newTree)
    {
        tree->forget(*this);
    }
    tree = newTree;
    if (tree)
    {
        displayScaleChanged();
    }
    for (const std::unique_ptr<Widget>& child : childList)
    {
        child->setTree(newTree);
    }
}

void Widget::setLength(Length length)
{
    boxLength = length;
    requestLayout();
}

void Widget::requestRedraw()
{
    if (tree)
    {
        tree->requestRedraw();
    }
}

void Widget::requestLayout()
{
    if (tree)
    {
        tree->requestLayout();
    }
}

Result<void> Widget::draw([[maybe_unused]] render::DrawList& list)
{
    return {};
}

bool Widget::handleEvent([[maybe_unused]] const platform::Event& event)
{
    return false;
}

bool Widget::runCommand([[maybe_unused]] std::string_view name)
{
    return false;
}

void Widget::layout()
{
    for (const std::unique_ptr<Widget>& child : childList)
    {
        place(*child, rect);
    }
}

void Widget::startDrag(std::unique_ptr<Drag> drag)
{
    if (tree)
    {
        tree->startDrag(std::move(drag));
    }
}

float Widget::displayScale() const
{
    return tree ? tree->displayScale() : 1.0f;
}

bool Widget::hasFocus() const
{
    return tree && tree->focus() == this;
}

void Widget::place(Widget& child, const Rect& where)
{
    child.rect = where;
    child.layout();
}

} // namespace osmium::ui
