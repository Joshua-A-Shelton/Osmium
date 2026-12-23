#pragma once

// Buttons that are a word or a symbol, for a widget to have in itself (the
// find box, the Search panel). The widget places and draws them, and asks
// which one was clicked; each stands for a command.

#include "core/Error.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "platform/Platform.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace osmium::editor {

class TextButtons
{
public:
    // With some room around it.
    static float widthOf(std::string_view label, const TextPainter& painter, const LineMetrics& metrics);

    void clear() // for placing them again
    {
        buttons.clear();
    }
    // Both texts must be constants. `isOn`: it's an option that applies.
    void add(std::string_view command, std::string_view label, const ui::Rect& rect, bool isOn = false)
    {
        buttons.push_back({command, label, rect, isOn});
    }

    // --- The widget's mouse events ---
    void press(const platform::Event& event);
    // The command of the button that was clicked, or "".
    std::string_view release(const platform::Event& event);
    // Whether something looks different now.
    bool pointerAt(float x, float y);
    bool pointerLeft();

    Result<void> draw(render::DrawList& list, TextPainter& painter, const Theme& theme, const LineMetrics& metrics,
                      float displayScale, uint16_t clip) const;

private:
    struct Button
    {
        std::string_view command;
        std::string_view label;
        ui::Rect rect;
        bool isOn;
    };
    std::string_view commandAt(float x, float y) const;

    std::vector<Button> buttons;
    std::string_view hovered; // a command, or ""
    std::string_view pressed; // it's run when released where it was pressed
};

} // namespace osmium::editor
