#pragma once

// A tab being dragged: its name follows the pointer, and the place where
// it would land is marked. PaneArea says where that is.

#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "ui/Drag.h"

#include <cstdint>
#include <string>

namespace osmium::editor {

class TabDrag : public ui::Drag
{
public:
    static constexpr std::string_view dragKind = "tab";

    TabDrag(uint64_t tab, std::string title, TextPainter& painter, const Theme& theme, const LineMetrics& metrics,
            float displayScale);

    std::string_view kind() const override
    {
        return dragKind;
    }
    Result<void> draw(render::DrawList& list, float x, float y, const ui::Rect& window,
                      const std::optional<ui::DropPlace>& place) const override;

    const uint64_t tab; // its number in the Workspace

private:
    std::string title;
    TextPainter& painter;
    const Theme& theme;
    LineMetrics metrics;
    float scale;
};

} // namespace osmium::editor
