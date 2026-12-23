#include "editor/PaneLayout.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace osmium::editor {

using ui::Direction;
using ui::Rect;

namespace {

// In logical pixels.
constexpr double usualWidth = 240;    // of a fixed pane
constexpr double usualHeight = 200;
constexpr float roomForOthers = 80;   // what fixed panes leave each other child, if there's room

Direction directionOf(Side side)
{
    return side == Side::Left || side == Side::Right ? Direction::Row : Direction::Column;
}

bool isBefore(Side side)
{
    return side == Side::Left || side == Side::Up;
}

} // namespace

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

// --- For storing it -------------------------------------------------------------------

bool PaneLayout::tidyUp(Node& node, std::vector<uint64_t>& seen)
{
    auto isUsable = [](double value) { return std::isfinite(value) && value > 0 && value < 1e6; };
    node.share = isUsable(node.share) ? node.share : 1;
    node.length = isUsable(node.length) ? node.length : 0;
    if (node.children.empty())
    {
        bool isNew = node.number != 0 && !std::ranges::contains(seen, node.number);
        seen.push_back(node.number);
        return isNew;
    }
    std::vector<Node> children;
    for (Node& child : node.children)
    {
        if (!tidyUp(child, seen))
        {
            continue;
        }
        if (!child.children.empty() && child.direction == node.direction)
        {
            std::ranges::move(child.children, std::back_inserter(children));
            continue;
        }
        children.push_back(std::move(child));
    }
    if (children.size() == 1)
    {
        Node only = std::move(children.front());
        only.share = node.share;
        only.length = node.length;
        node = std::move(only);
        return true;
    }
    node.children = std::move(children);
    return !node.children.empty();
}

void PaneLayout::numberSplits(Node& node)
{
    if (!node.children.empty())
    {
        node.number = ++lastSplit;
    }
    for (Node& child : node.children)
    {
        numberSplits(child);
    }
}

std::optional<PaneLayout> PaneLayout::fromTree(Node tree)
{
    std::vector<uint64_t> seen;
    if (!tidyUp(tree, seen))
    {
        return std::nullopt;
    }
    PaneLayout layout(0);
    layout.root = std::move(tree);
    layout.numberSplits(layout.root);
    if (!isVisible(layout.root))
    {
        layout.findPane(seen.back())->hidden = false;
    }
    return layout;
}

std::vector<uint64_t> PaneLayout::panes() const
{
    std::vector<uint64_t> numbers;
    for (const PanePlace& placed : place({}, {}).panes)
    {
        numbers.push_back(placed.pane);
    }
    return numbers;
}

bool PaneLayout::isVisible(const Node& node)
{
    return node.children.empty() ? !node.hidden : std::ranges::any_of(node.children, isVisible);
}

// Whether it keeps its length. Only for visible ones.
bool PaneLayout::isFixed(const Node& node)
{
    return node.children.empty() ? node.fixed : std::ranges::all_of(node.children, [](const Node& child) {
        return !isVisible(child) || isFixed(child);
    });
}

// What a new child should have to be about as large as the others.
double PaneLayout::averageShare(const Node& split)
{
    double total = 0;
    int count = 0;
    for (const Node& child : split.children)
    {
        if (!isFixed(child))
        {
            total += child.share;
            ++count;
        }
    }
    return count > 0 && total > 0 ? total / count : 1;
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

PaneLayout::Node* PaneLayout::findPane(uint64_t pane)
{
    auto isPane = [&](const Node& node) { return node.children.empty() && node.number == pane; };
    if (isPane(root))
    {
        return &root;
    }
    Node* parent = parentOf(root, pane);
    return parent ? &*std::ranges::find_if(parent->children, isPane) : nullptr;
}

void PaneLayout::wrap(Node& place, Side side, Node added)
{
    Node old = std::exchange(place, Node{});
    place.number = ++lastSplit;
    place.share = std::exchange(old.share, 1);
    place.length = std::exchange(old.length, 0); // that was along the other direction
    place.direction = directionOf(side);
    place.children.push_back(std::move(old));
    place.children.insert(isBefore(side) ? place.children.begin() : place.children.end(), std::move(added));
}

void PaneLayout::split(uint64_t pane, Side side, uint64_t newPane, bool fixed)
{
    Node* at = findPane(pane);
    if (!at)
    {
        return;
    }
    Node added;
    added.number = newPane;
    added.fixed = fixed;
    Node* parent = parentOf(root, pane);
    if (!parent || parent->direction != directionOf(side))
    {
        wrap(*at, side, std::move(added)); // takes the pane's place
        return;
    }
    if (fixed || at->fixed)
    {
        added.share = averageShare(*parent);
    }
    else
    {
        at->share /= 2;
        added.share = at->share;
    }
    auto place = parent->children.begin() + (at - parent->children.data());
    parent->children.insert(isBefore(side) ? place : place + 1, std::move(added));
}

void PaneLayout::addAtEdge(Side side, uint64_t newPane, bool fixed)
{
    Node added;
    added.number = newPane;
    added.fixed = fixed;
    if (root.children.empty() || root.direction != directionOf(side))
    {
        wrap(root, side, std::move(added));
        return;
    }
    added.share = averageShare(root);
    root.children.insert(isBefore(side) ? root.children.begin() : root.children.end(), std::move(added));
}

void PaneLayout::setFixed(uint64_t pane, bool fixed)
{
    Node* node = findPane(pane);
    if (!node || node->fixed == fixed)
    {
        return;
    }
    if (Node* parent = parentOf(root, pane); parent && !fixed)
    {
        node->share = averageShare(*parent); // it had none that meant anything
    }
    node->fixed = fixed;
}

void PaneLayout::hide(uint64_t pane)
{
    if (Node* node = findPane(pane); node && panes() != std::vector{pane})
    {
        node->hidden = true;
    }
}

bool PaneLayout::show(uint64_t pane)
{
    Node* node = findPane(pane);
    return node && std::exchange(node->hidden, false);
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
        only.length = split.children[i].length;
        if (only.children.empty() || only.direction != split.direction)
        {
            split.children[i] = std::move(only);
            continue;
        }
        // It runs our way, so its children become ours, in the same space.
        double total = 0;
        for (const Node& child : only.children)
        {
            total += isFixed(child) ? 0 : child.share;
        }
        for (Node& child : only.children)
        {
            child.share *= total > 0 ? only.share / total : 1;
        }
        auto at = split.children.erase(split.children.begin() + static_cast<std::ptrdiff_t>(i));
        split.children.insert(at, std::make_move_iterator(only.children.begin()),
                              std::make_move_iterator(only.children.end()));
        return; // a pane is in one place only
    }
}

void PaneLayout::remove(uint64_t pane)
{
    if (panes() == std::vector{pane})
    {
        return;
    }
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
    std::vector<PanePlace> places = place({0, 0, 1 << 20, 1 << 20}, {}).panes;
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

// --- Where everything goes ----------------------------------------------------------

float PaneLayout::gapOf(const Node& split, float length, float thickness)
{
    auto gaps = std::ranges::count_if(split.children, isVisible) - 1;
    return gaps > 0 ? std::min(thickness, std::floor(length / static_cast<float>(gaps))) : 0; // squeezed very small
}

std::vector<float> PaneLayout::lengthsOf(const Node& split, float length, float gap, float scale)
{
    // First what each would have if there were enough room: a length for the
    // fixed ones, a share for the others.
    double usual = split.direction == Direction::Row ? usualWidth : usualHeight;
    std::vector<double> wanted;
    double fixedTotal = 0;
    double shareTotal = 0;
    int visible = 0;
    int sharing = 0;
    for (const Node& child : split.children)
    {
        double& want = wanted.emplace_back(0);
        if (!isVisible(child))
        {
            continue;
        }
        ++visible;
        if (isFixed(child))
        {
            want = (child.length > 0 ? child.length : usual) * static_cast<double>(scale);
            fixedTotal += want;
        }
        else
        {
            want = child.share;
            shareTotal += want;
            ++sharing;
        }
    }
    double space = std::max(0.0, static_cast<double>(length) - static_cast<double>(gap) * std::max(0, visible - 1));
    double room = std::max(space - static_cast<double>(roomForOthers * scale) * sharing, space / 2);
    double forFixed = sharing == 0 ? space : std::min(fixedTotal, room);

    // The edges are rounded, not the lengths, so errors don't add up.
    std::vector<float> lengths;
    double end = 0;
    double edge = 0;
    for (size_t i = 0; i < split.children.size(); ++i)
    {
        const Node& child = split.children[i];
        if (isVisible(child))
        {
            end += isFixed(child) ? wanted[i] / fixedTotal * forFixed
                                  : (shareTotal > 0 ? wanted[i] / shareTotal : 1.0 / sharing) * (space - forFixed);
        }
        double next = std::round(std::min(space, end));
        lengths.push_back(static_cast<float>(next - edge));
        edge = next;
    }
    return lengths;
}

PaneLayout::Places PaneLayout::place(const Rect& area, Units units) const
{
    Places places;
    placeNode(root, area, units, places);
    return places;
}

void PaneLayout::placeNode(const Node& node, const Rect& area, Units units, Places& places)
{
    if (node.children.empty())
    {
        places.panes.push_back({node.number, area});
        return;
    }
    bool row = node.direction == Direction::Row;
    float length = row ? area.width : area.height;
    // A stretch of the area along the split, as a rectangle.
    auto stretch = [&](float start, float along) {
        return row ? Rect{start, area.y, along, area.height} : Rect{area.x, start, area.width, along};
    };
    float gap = gapOf(node, length, units.divider);
    std::vector<float> lengths = lengthsOf(node, length, gap, units.scale);
    std::optional<size_t> before; // the last visible one so far
    float at = row ? area.x : area.y;
    for (size_t i = 0; i < node.children.size(); ++i)
    {
        if (!isVisible(node.children[i]))
        {
            continue;
        }
        if (before)
        {
            places.dividers.push_back({{node.number, *before}, node.direction, stretch(at, gap),
                                       at - lengths[*before], at + gap + lengths[i], length});
            at += gap;
        }
        placeNode(node.children[i], stretch(at, lengths[i]), units, places);
        at += lengths[i];
        before = i;
    }
}

void PaneLayout::moveDivider(const DividerPlace& divider, float before, Units units)
{
    Node* split = findSplit(root, divider.divider.split);
    if (!split || divider.divider.index >= split->children.size())
    {
        return;
    }
    size_t first = divider.divider.index;
    size_t second = first + 1;
    while (second < split->children.size() && !isVisible(split->children[second]))
    {
        ++second;
    }
    if (second == split->children.size())
    {
        return;
    }
    // Everyone's length as it is now, but for the two. The others keep
    // theirs, whichever way it's decided.
    std::vector<float> lengths = lengthsOf(*split, divider.splitLength,
                                           gapOf(*split, divider.splitLength, units.divider), units.scale);
    float both = lengths[first] + lengths[second];
    lengths[first] = std::clamp(before, 0.0f, both);
    lengths[second] = both - lengths[first];
    for (size_t i = 0; i < lengths.size(); ++i)
    {
        Node& child = split->children[i];
        if (!isVisible(child))
        {
            continue;
        }
        if (isFixed(child))
        {
            child.length = std::max(1.0, static_cast<double>(lengths[i] / units.scale));
        }
        else
        {
            child.share = static_cast<double>(lengths[i]);
        }
    }
}

void PaneLayout::evenOut(Divider divider)
{
    if (Node* split = findSplit(root, divider.split))
    {
        for (Node& child : split->children)
        {
            child.share = 1;
            child.length = 0;
        }
    }
}

} // namespace osmium::editor
