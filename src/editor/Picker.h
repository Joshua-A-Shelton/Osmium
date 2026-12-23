#pragma once

// A box to pick something from a list by typing part of it: the command
// palette and quick open. It's an overlay (ui::Tree) near the top of the
// window with a field and, below it, the rows that match. What those are,
// and in what order, is the PickerList's.

#include "editor/PickerList.h"
#include "editor/TextField.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct PickerStyle
{
    // Sizes in logical units: multiplied by the display scale.
    float width = 620.0f;
    float top = 60.0f; // from the window's top
    float padding = 6.0f;
    float fontSize = 13.0f;
    float lineSpacing = 1.9f; // a row's height, as a multiple of the font size
    size_t maxRows = 12;
};

class Picker : public ui::Widget
{
public:
    // `showCommand` is the command that opens it: given again, it closes it.
    // The list may outlive it, but then does nothing here.
    Picker(TextPainter& painter, const Theme& theme, std::shared_ptr<PickerList> list, std::string_view showCommand,
           PickerStyle style = {});
    ~Picker() override;

    // Called to close it: with the choice of the row that was picked, or ""
    // if the user just left.
    void setOnClose(std::function<void(std::string choice)> callback)
    {
        onClose = std::move(callback);
    }
    // Called after the field's text or caret changed.
    void setOnFieldChanged(std::function<void()> callback)
    {
        onFieldChanged = std::move(callback);
    }
    TextField& field()
    {
        return *textField;
    }
    // Where a row is. Only those from firstRow() to visibleRows() after it
    // are shown.
    ui::Rect rowRect(size_t row) const;

    ui::Rect overlayRect(const ui::Rect& window) const override;
    bool pressedOutside() override;
    Result<void> draw(render::DrawList& drawList) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override
    {
        return paletteContext;
    }
    void pointerLeft() override;

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const;
    float padding() const;
    size_t visibleRows() const; // how many fit
    std::optional<size_t> rowAt(float x, float y) const;
    void close(std::string choice);
    void pickSelected();
    void listChanged();
    void move(long rows);
    void fieldChanged();
    void revealSelected();
    void setHover(std::optional<size_t> row);
    Result<void> drawRow(render::DrawList& drawList, size_t row, uint16_t clip);
    // Draws text with the matched bytes in another color, up to `right`.
    // Gives back where it ends.
    Result<float> drawMatched(render::DrawList& drawList, std::string_view text, std::span<const size_t> matched,
                              float x, float baseline, float right, render::Color color, uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    PickerStyle style;
    std::shared_ptr<PickerList> list;
    std::string showCommand;
    TextField* textField;
    std::string query; // what the list is filtered by
    std::function<void(std::string)> onClose;
    std::function<void()> onFieldChanged;
    size_t firstRow = 0;  // the topmost one shown
    float wheelRows = 0;  // fractions of a row a touchpad has scrolled
    std::optional<size_t> hover;
    std::optional<size_t> pressed; // a row is picked when released where pressed
    bool pickWhenReady = false;    // Enter came before the rows for what's typed
};

} // namespace osmium::editor
