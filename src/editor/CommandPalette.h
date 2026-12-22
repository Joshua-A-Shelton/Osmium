#pragma once

// The command palette: an overlay (ui::Tree) near the top of the window
// with a field to type in and, below it, the commands that match, each
// with its shortcut. What it lists, and in what order, is PaletteList's.

#include "editor/PaletteList.h"
#include "editor/TextField.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct CommandPaletteStyle
{
    // Sizes in logical units: multiplied by the display scale.
    float width = 620.0f;
    float top = 60.0f; // from the window's top
    float padding = 6.0f;
    float fontSize = 13.0f;
    float lineSpacing = 1.9f; // a row's height, as a multiple of the font size
    size_t maxRows = 12;
};

class CommandPalette : public ui::Widget
{
public:
    CommandPalette(TextPainter& painter, const Theme& theme, std::vector<PaletteEntry> entries, CommandPaletteStyle style = {});

    // Called to close it: with the command to run after that, or "" if the
    // user just left.
    void setOnClose(std::function<void(std::string command)> callback)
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
    const PaletteList& list() const
    {
        return paletteList;
    }
    // Where a row is. Only those from firstRow() to visibleRows() after it
    // are shown.
    ui::Rect rowRect(size_t row) const;

    ui::Rect overlayRect(const ui::Rect& window) const override;
    bool pressedOutside() override;
    Result<void> draw(render::DrawList& list) override;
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
    void close(std::string command);
    void move(long rows);
    void fieldChanged();
    void revealSelected();
    void setHover(std::optional<size_t> row);
    Result<void> drawRow(render::DrawList& list, size_t row, uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    CommandPaletteStyle style;
    PaletteList paletteList;
    TextField* textField;
    std::string query; // what the list is filtered by
    std::function<void(std::string)> onClose;
    std::function<void()> onFieldChanged;
    size_t firstRow = 0;  // the topmost one shown
    float wheelRows = 0;  // fractions of a row a touchpad has scrolled
    std::optional<size_t> hover;
    std::optional<size_t> pressed; // a row runs when released where pressed
};

} // namespace osmium::editor
