#include "ui/Box.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace osmium::ui {

float Box::wantedLength(const Widget& child) const
{
    switch (child.length().kind)
    {
    case Length::Kind::Fixed:
        return child.length().value * displayScale();
    case Length::Kind::Natural:
    {
        Size size = child.naturalSize();
        return along == Direction::Row ? size.width : size.height;
    }
    case Length::Kind::Share:
        return 0;
    }
    return 0;
}

Size Box::naturalSize() const
{
    float length = 0;
    float across = 0;
    for (const std::unique_ptr<Widget>& child : children())
    {
        Size size = child->naturalSize();
        length += wantedLength(*child);
        across = std::max(across, along == Direction::Row ? size.height : size.width);
    }
    return along == Direction::Row ? Size{length, across} : Size{across, length};
}

void Box::layout()
{
    const Rect& box = bounds();
    float total = along == Direction::Row ? box.width : box.height;

    float left = total; // not given out yet
    float weights = 0;
    std::vector<float> lengths;
    for (const std::unique_ptr<Widget>& child : children())
    {
        float length = std::clamp(wantedLength(*child), 0.0f, left);
        lengths.push_back(length);
        left -= length;
        if (child->length().kind == Length::Kind::Share)
        {
            weights += child->length().value;
        }
    }

    float position = 0;
    for (size_t i = 0; i < lengths.size(); ++i)
    {
        Widget& child = *children()[i];
        if (child.length().kind == Length::Kind::Share && weights > 0)
        {
            lengths[i] = left * child.length().value / weights;
        }
        // Rounding the edges, not the lengths, keeps errors from adding up.
        float start = std::round(position);
        position += lengths[i];
        float end = std::round(position);
        place(child, along == Direction::Row ? Rect{box.x + start, box.y, end - start, box.height}
                                             : Rect{box.x, box.y + start, box.width, end - start});
    }
}

} // namespace osmium::ui
