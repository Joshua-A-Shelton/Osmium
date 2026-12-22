#pragma once

// How a window's area is divided among its panes (spec §10.5): rows and
// columns, nested any way. It knows panes only by number; what's in them is
// the Workspace's. No widgets here, so all of it is unit tested.
//
// There's always at least one pane. A split has two or more children, and
// never one that runs in its own direction: that one's children are its own.

#include "ui/Box.h"
#include "ui/Widget.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace osmium::editor {

enum class Side
{
    Left,
    Right,
    Up,
    Down,
};

// Which edge of an area a point is near, for dropping something there:
// within a quarter of the area's size from it. Nothing in the middle.
std::optional<Side> edgeNear(const ui::Rect& area, float x, float y);
// The half of an area on that side.
ui::Rect halfOf(const ui::Rect& area, Side side);

class PaneLayout
{
public:
    explicit PaneLayout(uint64_t firstPane);

    // The panes, from left to right and top to bottom.
    std::vector<uint64_t> panes() const;

    // Gives half of a pane's space, on that side, to a new one.
    void split(uint64_t pane, Side side, uint64_t newPane);
    // Takes a pane out; the others in its row or column share its space.
    // Does nothing if it's the only one.
    void remove(uint64_t pane);
    // The panes that touch this one on that side.
    std::vector<uint64_t> neighbors(uint64_t pane, Side side) const;

    // A divider lies between two children of a split.
    struct Divider
    {
        uint64_t split = 0;
        size_t index = 0; // between this child and the next
        bool operator==(const Divider&) const = default;
    };
    // Gives the child before the divider this part (0 to 1) of what the two
    // beside it have.
    void moveDivider(Divider divider, double fraction);
    // Makes all children of the divider's split the same size.
    void evenOut(Divider divider);

    // --- Where everything goes ---
    struct PanePlace
    {
        uint64_t pane = 0;
        ui::Rect rect;
    };
    struct DividerPlace
    {
        Divider divider;
        ui::Direction direction = ui::Direction::Row; // the split's: a Row's dividers are upright
        ui::Rect rect;
        float start = 0; // where the child before it starts, along the split
        float end = 0;   // and where the one after it ends
    };
    struct Places
    {
        std::vector<PanePlace> panes; // in the order of panes()
        std::vector<DividerPlace> dividers;
    };
    // Divides `area`, with dividers this thick, on whole pixels.
    Places place(const ui::Rect& area, float dividerThickness) const;

private:
    // A pane, or a split if it has children.
    struct Node
    {
        uint64_t number = 0; // the pane's, or the split's own (they're counted apart)
        double share = 1;    // of its split's space, relative to its siblings'
        ui::Direction direction = ui::Direction::Row;
        std::vector<Node> children;
    };

    static Node* parentOf(Node& node, uint64_t pane);
    static Node* findSplit(Node& node, uint64_t split);
    static void removeFrom(Node& split, uint64_t pane);
    static void placeNode(const Node& node, const ui::Rect& area, float thickness, Places& places);

    Node root;
    uint64_t lastSplit = 0;
};

} // namespace osmium::editor
