#pragma once

// A row or a column: places its children one after another along its
// direction, each as long as its Length says and filling the box across
// it (spec §10.1). Nested boxes make up every layout.

#include "ui/Widget.h"

namespace osmium::ui {

enum class Direction
{
    Row,    // left to right
    Column, // top to bottom
};

class Box : public Widget
{
public:
    explicit Box(Direction direction) : along(direction)
    {
    }

    // The children's natural and fixed lengths added up; across, the
    // largest.
    Size naturalSize() const override;

protected:
    // Fixed and natural children get their length first, in order, as far
    // as there is room; the rest is divided among the shares. Edges fall on
    // whole pixels, and neighbours share theirs, so there are no gaps.
    void layout() override;

private:
    // A child's length along the box, or 0 for a share.
    float wantedLength(const Widget& child) const;

    Direction along;
};

} // namespace osmium::ui
