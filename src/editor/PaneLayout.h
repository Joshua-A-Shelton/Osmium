#pragma once

// How a window's area is divided among its panes (spec §10.5): rows and
// columns, nested any way. It knows panes only by number; what's in them is
// the Workspace's. No widgets here, so all of it is unit tested.
//
// There's always at least one pane. A split has two or more children, and
// never one that runs in its own direction: that one's children are its own.
//
// Panes share the space, except **fixed** ones (with only panels in them),
// which keep their width in a row, or height in a column, when the window's
// size changes. A split of fixed panes only is fixed too. If there's nothing
// else to fill the space, they share it as well.
//
// A pane can be hidden, and shown again in the same place: the layout then
// looks as if it weren't there. At least one is always visible.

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

    // --- For storing it ---
    // A pane, or a split if it has children.
    struct Node
    {
        uint64_t number = 0; // the pane's, or the split's own (they're counted apart)
        double share = 1;    // of its split's space, relative to its siblings'
        double length = 0;   // instead, while it's fixed; 0 for the usual one
        bool fixed = false;  // a pane's; for a split, see isFixed()
        bool hidden = false; // only for a pane
        ui::Direction direction = ui::Direction::Row;
        std::vector<Node> children;
    };
    const Node& tree() const
    {
        return root;
    }
    // A layout from such a tree. What's wrong with it is put right, as it may
    // come from a file. Nothing if there's no pane in it.
    static std::optional<PaneLayout> fromTree(Node tree);

    // The visible panes, from left to right and top to bottom.
    std::vector<uint64_t> panes() const;

    // Adds a pane on that side of another. If neither is fixed, it gets half
    // of the other's space.
    void split(uint64_t pane, Side side, uint64_t newPane, bool fixed = false);
    // Adds a pane on that side of all others.
    void addAtEdge(Side side, uint64_t newPane, bool fixed = false);
    // Takes a pane out; the others in its row or column share its space.
    // Does nothing if it's the only visible one.
    void remove(uint64_t pane);
    void setFixed(uint64_t pane, bool fixed);
    void hide(uint64_t pane); // not the only visible one
    // Shows a hidden pane again. False if there's no such hidden pane.
    bool show(uint64_t pane);
    // The panes that touch this one on that side.
    std::vector<uint64_t> neighbors(uint64_t pane, Side side) const;

    // A divider lies between two children of a split.
    struct Divider
    {
        uint64_t split = 0;
        size_t index = 0; // between this child and the next visible one
        bool operator==(const Divider&) const = default;
    };
    // Makes all children of the divider's split the same size, or the usual
    // size if they're fixed.
    void evenOut(Divider divider);

    // --- Where everything goes ---
    struct Units
    {
        float divider = 0; // how thick dividers are, in pixels
        float scale = 1;   // the display's: fixed sizes are kept in logical pixels
    };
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
        float splitLength = 0; // of the whole split
    };
    struct Places
    {
        std::vector<PanePlace> panes; // in the order of panes()
        std::vector<DividerPlace> dividers;
    };
    // Divides `area`, on whole pixels.
    Places place(const ui::Rect& area, Units units) const;
    // Makes the child before the divider this long, at the cost of the one
    // after it. Only those two change.
    void moveDivider(const DividerPlace& divider, float before, Units units);

private:
    // How long each child is, on whole pixels; 0 for hidden ones.
    static std::vector<float> lengthsOf(const Node& split, float length, float gap, float scale);
    static float gapOf(const Node& split, float length, float thickness);
    static bool isVisible(const Node& node);
    static bool isFixed(const Node& node);
    static double averageShare(const Node& split);
    static Node* parentOf(Node& node, uint64_t pane);
    Node* findPane(uint64_t pane);
    static Node* findSplit(Node& node, uint64_t split);
    static bool tidyUp(Node& node, std::vector<uint64_t>& seen); // false if there's nothing in it
    void numberSplits(Node& node);
    static void removeFrom(Node& split, uint64_t pane);
    static void placeNode(const Node& node, const ui::Rect& area, Units units, Places& places);
    void wrap(Node& place, Side side, Node added); // in a split of the two

    Node root;
    uint64_t lastSplit = 0;
};

} // namespace osmium::editor
