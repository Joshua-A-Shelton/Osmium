#pragma once

// A one-line text field (the command palette's, the find box's, and for
// renaming). It's a Buffer limited to one line, so undo, word movement,
// selections and the clipboard work as they do in a file.

#include "editor/TextState.h"
#include "editor/Commands.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <functional>
#include <string>
#include <string_view>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct TextFieldStyle
{
    float fontSize = 14.0f;   // in logical units: multiplied by the display scale
    float lineSpacing = 2.0f; // the field's height, as a multiple of the font size
    float caretWidth = 2.0f;  // logical units
};

class TextField : public ui::Widget
{
public:
    // `hint` is shown while the field is empty. `text` is what's in it at
    // first; undo doesn't go back further.
    TextField(TextPainter& painter, const Theme& theme, std::string hint, TextFieldStyle style = {},
              std::string_view text = {});

    std::string text() const
    {
        return buffer.text().text();
    }
    void setText(std::string_view text); // not by the user: nobody is told
    void select(size_t start, size_t end) // the caret goes to the end
    {
        state.setSelection(start, end);
        requestRedraw();
    }
    // Called after the text or the caret changed.
    void setOnChanged(std::function<void()> callback)
    {
        onChanged = std::move(callback);
    }
    void setOnError(std::function<void(const Error&)> callback)
    {
        onError = std::move(callback);
    }
    // Called when it's given the keyboard focus.
    void setOnFocused(std::function<void()> callback)
    {
        onFocused = std::move(callback);
    }
    void setCaretVisible(bool visible); // for blinking
    ui::Rect caretRect() const;

    ui::Size naturalSize() const override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override
    {
        return fieldContext;
    }
    bool takesFocus() const override
    {
        return true;
    }
    void focusGained() override;
    platform::PointerShape pointerShape(float, float) const override
    {
        return platform::PointerShape::Text;
    }

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const;
    float textLeft() const; // where the text starts when not scrolled
    float visibleWidth() const;
    float widthUpTo(size_t offset) const;
    float xOf(size_t offset) const;
    size_t offsetAt(float x) const;
    void changed();
    void revealCaret();

    TextPainter& painter;
    const Theme& theme;
    TextFieldStyle style;
    std::string hint;
    Buffer buffer;
    TextState state;
    std::function<void()> onChanged;
    std::function<void(const Error&)> onError;
    std::function<void()> onFocused;
    float scrolled = 0; // sideways, in pixels, if the text doesn't fit
    bool caretVisible = true;
    bool dragging = false;
};

} // namespace osmium::editor
