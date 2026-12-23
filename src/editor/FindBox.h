#pragma once

// The find box (spec §10.6): a row between a pane's tabs and its text, with
// what to look for, the options and the number of matches; and below it, if
// it's wanted, a second row for replacing. Closed, it has no height.
//
// What's typed goes into the FindSettings, which all boxes share. The rest is
// the pane's Finder's.

#include "editor/Finder.h"
#include "editor/TextField.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct FindBoxStyle
{
    // In logical units: multiplied by the display scale.
    float padding = 5.0f;
    float gap = 4.0f; // between the parts of a row
    float fontSize = 13.0f;
    float lineSpacing = 1.8f; // a row's height, as a multiple of the font size
};

class FindBox : public ui::Widget
{
public:
    FindBox(TextPainter& painter, const Theme& theme, FindSettings& settings, Finder& finder, FindBoxStyle style = {});

    // Called when one of its fields was given the keyboard.
    void setOnFocused(std::function<void()> callback)
    {
        onFocused = std::move(callback);
    }
    // Called after anything the user did here: it was opened or closed, or
    // a field's text or caret changed.
    void setOnChanged(std::function<void()> callback)
    {
        onChanged = std::move(callback);
    }
    void setOnError(std::function<void(const Error&)> callback);

    // The one that has the keyboard, or would if the pane had it. Null if
    // that's the text.
    TextField* focusedField() const;
    void leaveFields() // the keyboard is the text's now
    {
        focus = Focus::Text;
    }
    // Another box may have changed the settings, or an edit the matches.
    void sync();

    // Its commands ("find."), also when they're given in the text.
    bool runCommand(std::string_view name) override;
    ui::Size naturalSize() const override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    std::string_view keyContext() const override;
    void pointerLeft() override;

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    enum class Focus
    {
        Text,
        Query,
        Replacement,
    };
    struct Button
    {
        std::string_view command;
        std::string_view label;
        ui::Rect rect;
        bool isOn = false; // an option that applies
    };

    LineMetrics metrics() const;
    void open(bool withReplacement);
    void close();
    void setFocus(Focus where);
    void toggle(bool& option);
    void toggleLimit();
    void fieldChanged();
    void changed();
    std::string countText() const;
    const Button* buttonAt(float x, float y) const;
    Result<void> drawLabel(render::DrawList& list, std::string_view text, const ui::Rect& where, render::Color color,
                           uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    FindSettings& settings;
    Finder& finder;
    FindBoxStyle style;
    TextField* queryField;
    TextField* replacementField;
    std::function<void()> onFocused;
    std::function<void()> onChanged;
    bool isOpen = false;
    bool replaces = false; // the second row is there
    Focus focus = Focus::Text;
    std::vector<Button> buttons; // those there's room for
    ui::Rect countRect;
    std::string_view hovered; // a button's command, or ""
    std::string_view pressed; // it's run when released where it was pressed
};

} // namespace osmium::editor
