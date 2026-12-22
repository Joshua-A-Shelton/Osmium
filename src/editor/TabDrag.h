#pragma once

// A tab being dragged. Over a row of tabs, the TabBar shows it as one of
// them. Elsewhere its name follows the pointer, and the place where it would
// land is marked. PaneArea says where that is.

#include "editor/TabBar.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "ui/Drag.h"

#include <optional>
#include <string_view>

namespace osmium::editor {

class TabDrag : public ui::Drag
{
public:
    static constexpr std::string_view dragKind = "tab";

    // `grabbedAt` is how far from the tab's left end the pointer has it.
    TabDrag(TabBar::Tab tab, float grabbedAt, TextPainter& painter, const Theme& theme, const LineMetrics& metrics,
            float displayScale);

    std::string_view kind() const override
    {
        return dragKind;
    }
    Result<void> draw(render::DrawList& list, float x, float y, const ui::Rect& window,
                      const std::optional<ui::DropPlace>& place) const override;

    const TabBar::Tab tab; // its id is its number in the Workspace
    const float grabbedAt;

private:
    TextPainter& painter;
    const Theme& theme;
    LineMetrics metrics;
    float scale;
};

} // namespace osmium::editor
