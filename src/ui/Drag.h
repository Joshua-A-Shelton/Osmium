#pragma once

// Something being dragged with the mouse to another widget (spec §10.5):
// what it is, and how it looks on the way.
//
// A widget starts one with Widget::startDrag() once the pointer has moved
// with the button held. From then on the Tree has it: it asks the widgets
// under the pointer where it would land (Widget::dropPlace), and tells one
// of them when it's dropped there (Widget::drop).

#include "core/Error.h"
#include "ui/Widget.h"

#include <optional>
#include <string_view>

namespace osmium::ui {

class Drag
{
public:
    Drag() = default;
    virtual ~Drag() = default;
    Drag(const Drag&) = delete;
    Drag& operator=(const Drag&) = delete;

    // What's dragged, for a widget to tell whether it's something it takes;
    // if so, it knows which class to static_cast to.
    virtual std::string_view kind() const = 0;
    // Drawn on top of everything: what follows the pointer, and the place
    // where it would land, if there is one.
    virtual Result<void> draw(render::DrawList& list, float x, float y, const Rect& window,
                              const std::optional<DropPlace>& place) const = 0;
};

} // namespace osmium::ui
