#include "editor/PaneLayout.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace osmium::editor {

using ui::Direction;
using ui::Rect;

std::optional<Side> edgeNear(const Rect& area, float x, float y)
{
    if (area.width <= 0 || area.height <= 0)
    {
        return std::nullopt;
    }
    float across = (x - area.x) / area.width; // 0 to 1
    float down = (y - area.y) / area.height;
    std::pair<float, Side> nearest = std::min({std::pair(across, Side::Left), std::pair(1 - across, Side::Right),
                                               std::pair(down, Side::Up), std::pair(1 - down, Side::Down)});
    return nearest.first < 0.25f ? std::optional(nearest.second) : std::nullopt;
}

Rect halfOf(const Rect& area, Side side)
{
    Rect half = area;
    if (side == Side::Left || side == Side::Right)
    {
        half.width = std::round(area.width / 2);
        half.x += side == Side::Right ? area.width - half.width : 0;
    }
    else
    {
        half.height = std::round(area.height / 2);
        half.y += side == Side::Down ? area.height - half.height : 0;
    }
    return half;
}

PaneLayout::PaneLayout(uint64_t firstPane)
{
    root.number = firstPane;
}

std::vector<uint64_t> PaneLayout::panes() const
{
    std::vector<uint64_t> numbers;
    for (const PanePlace& placed : place({}, 0).panes)
    {
        numbers.push_back(placed.pane);
    }
    return numbers;
}

// The split that has this pane as a child, or null.
PaneLayout::Node* PaneLayout::parentOf(Node& node, uint64_t pane)
{
    for (Node& child : node.children)
    {
        if (child.children.empty() && child.number == pane)
        {
            return &node;
        }
        if (Node* found = parentOf(child, pane))
        {
            return found;
        }
    }
    return nullptr;
}

PaneLayout::Node* PaneLayout::findSplit(Node& node, uint64_t split)
{
    if (!node.children.empty() && node.number == split)
    {
        return &node;
    }
    for (Node& child : node.children)
    {
        if (Node* found = findSplit(child, split))
        {
            return found;
        }
    }
    return nullptr;
}

void PaneLayout::split(uint64_t pane, Side side, uint64_t newPane)
{
    Direction direction = side == Side::Left || side == Side::Right ? Direction::Row : Direction::Column;
    bool before = side == Side::Left || side == Side::Up;
    Node added;
    added.number = newPane;

    auto isPane = [&](const Node& node) { return node.children.empty() && node.number == pane; };
    Node* parent = parentOf(root, pane);
    if (!parent && !isPane(root))
    {
        return; // no such pane
    }
    if (parent && parent->direction == direction)
    {
        auto at = std::ranges::find_if(parent->children, isPane);
        at->share /= 2;
        added.share = at->share;
        parent->children.insert(before ? at : at + 1, std::move(added));
        return;
    }
    // Another direction: the pane's place is taken by a split of the two.
    Node& place = parent ? *std::ranges::find_if(parent->children, isPane) : root;
    Node old = std::exchange(place, Node{});
    place.number = ++lastSplit;
    place.share = std::exchange(old.share, 1);
    place.direction = direction;
    place.children.push_back(std::move(old));
    place.children.insert(before ? place.children.begin() : place.children.end(), std::move(added));
}

void PaneLayout::removeFrom(Node& split, uint64_t pane)
{
    std::erase_if(split.children, [&](const Node& child) { return child.children.empty() && child.number == pane; });
    for (size_t i = 0; i < split.children.size(); ++i)
    {
        if (split.children[i].children.empty())
        {
            continue;
        }
        removeFrom(split.children[i], pane);
        if (split.children[i].children.size() > 1)
        {
            continue;
        }
        // Only one left in it: that one takes its place.
        Node only = std::move(split.children[i].children.front());
        only.share = split.children[i].share;
        if (only.children.empty() || only.direction != split.direction)
        {
            split.children[i] = std::move(only);
            continue;
        }
        // It runs our way, so its children become ours, in the same space.
        double total = 0;
        for (const Node& child : only.children)
        {
            total += child.share;
        }
        for (Node& child : only.children)
        {
            child.share *= only.share / total;
        }
        auto at = split.children.erase(split.children.begin() + static_cast<std::ptrdiff_t>(i));
        split.children.insert(at, std::make_move_iterator(only.children.begin()),
                              std::make_move_iterator(only.children.end()));
        return; // a pane is in one place only
    }
}

void PaneLayout::remove(uint64_t pane)
{
    removeFrom(root, pane);
    if (root.children.size() == 1)
    {
        Node only = std::move(root.children.front());
        root = std::move(only);
        root.share = 1;
    }
}

std::vector<uint64_t> PaneLayout::neighbors(uint64_t pane, Side side) const
{
    // Placed in a large square without gaps: panes that touch then share an
    // edge exactly, as whole numbers.
    std::vector<PanePlace> places = place({0, 0, 1 << 20, 1 << 20}, 0).panes;
    auto self = std::ranges::find(places, pane, &PanePlace::pane);
    std::vector<uint64_t> found;
    if (self == places.end())
    {
        return found;
    }
    const Rect& a = self->rect;
    for (const PanePlace& other : places)
    {
        const Rect& b = other.rect;
        bool besides = std::max(a.y, b.y) < std::min(a.y + a.height, b.y + b.height);
        bool above = std::max(a.x, b.x) < std::min(a.x + a.width, b.x + b.width);
        bool touches = false;
        switch (side)
        {
        case Side::Left: touches = besides && b.x + b.width == a.x; break;
        case Side::Right: touches = besides && b.x == a.x + a.width; break;
        case Side::Up: touches = above && b.y + b.height == a.y; break;
        case Side::Down: touches = above && b.y == a.y + a.height; break;
        }
        if (touches)
        {
            found.push_back(other.pane);
        }
    }
    return found;
}

void PaneLayout::moveDivider(Divider divider, double fraction)
{
    Node* split = findSplit(root, divider.split);
    if (split && divider.index + 1 < split->children.size())
    {
        Node& before = split->children[divider.index];
        Node& after = split->children[divider.index + 1];
        double both = before.share + after.share;
        before.share = both * std::clamp(fraction, 0.0, 1.0);
        after.share = both - before.share;
    }
}

void PaneLayout::evenOut(Divider divider)
{
    if (Node* split = findSplit(root, divider.split))
    {
        for (Node& child : split->children)
        {
            child.share = 1;
        }
    }
}

PaneLayout::Places PaneLayout::place(const Rect& area, float dividerThickness) const
{
    Places places;
    placeNode(root, area, dividerThickness, places);
    return places;
}

void PaneLayout::placeNode(const Node& node, const Rect& area, float thickness, Places& places)
{
    if (node.children.empty())
    {
        places.panes.push_back({node.number, area});
        return;
    }
    bool row = node.direction == Direction::Row;
    float origin = row ? area.x : area.y;
    // A stretch of the area along the split, as a rectangle.
    auto stretch = [&](float start, float end) {
        float length = std::max(0.0f, end - start);
        return row ? Rect{start, area.y, length, area.height} : Rect{area.x, start, area.width, length};
    };
    double total = 0;
    for (const Node& child : node.children)
    {
        total += child.share;
    }
    size_t count = node.children.size();
    float length = row ? area.width : area.height;
    float gap = std::min(thickness, std::floor(length / static_cast<float>(count - 1))); // squeezed very small
    double space = length - gap * static_cast<float>(count - 1);

    // The edges are rounded, not the lengths, so errors don't add up. Each
    // is worked out once: neighbors have to agree on it.
    std::vector<float> starts;
    std::vector<float> ends;
    float edge = 0; // without the gaps
    double shares = 0;
    for (size_t i = 0; i < count; ++i)
    {
        float offset = origin + gap * static_cast<float>(i);
        starts.push_back(offset + edge);
        shares += node.children[i].share;
        edge = static_cast<float>(std::round(space * std::min(1.0, shares / total)));
        ends.push_back(offset + edge);
    }
    for (size_t i = 0; i < count; ++i)
    {
        placeNode(node.children[i], stretch(starts[i], ends[i]), thickness, places);
        if (i + 1 < count)
        {
            places.dividers.push_back({{node.number, i}, node.direction, stretch(ends[i], ends[i] + gap),
                                       starts[i], ends[i + 1]});
        }
    }
}

} // namespace osmium::editor
