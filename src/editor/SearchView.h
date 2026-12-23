#pragma once

// The Search panel (spec §10.6): finds a text in all files of the folder,
// and replaces it. At the top are the fields and the options, below them
// what was found: each file, and its lines. Only the rows in view are drawn.
//
// What was found is the FolderSearch's. The keys are commands: "search." for
// the panel, "results." for the rows.

#include "core/Error.h"
#include "editor/FolderReplace.h"
#include "editor/FolderSearch.h"
#include "editor/PanelWidgets.h"
#include "editor/TextButtons.h"
#include "editor/TextField.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "ui/Widget.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct SearchViewStyle
{
    // In logical units: multiplied by the display scale.
    float padding = 5.0f;
    float fontSize = 13.0f;
    float lineSpacing = 1.7f;  // a row's height, as a multiple of the font size
    float fieldSpacing = 1.8f; // the same for fields and buttons
};

class SearchView : public Panel
{
public:
    struct Host
    {
        std::function<void()> focused; // it was given the keyboard
        std::function<void()> leave;   // it should give that back to the text
        std::function<void()> changed; // a field's text or caret, or which one is typed in
        std::function<void()> openSelected;
        std::function<void(const Error&)> failed;
    };

    SearchView(TextPainter& painter, const Theme& theme, FolderSearch& search, FolderReplace& replace, Host host,
               SearchViewStyle style = {});

    // Gives the keyboard to the first field, for a search. With a text, it
    // looks for that.
    void open(bool withReplacement, const std::optional<std::string>& text);
    // The search has something new.
    void searchChanged();

    TextField* openField() const override;
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override;
    void pointerLeft() override;
    bool takesFocus() const override
    {
        return true;
    }
    void focusGained() override; // the rows have it

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    enum class Focus
    {
        Query,
        Replacement,
        Rows,
    };

    LineMetrics rowMetrics() const;
    LineMetrics fieldMetrics() const;
    void setFocus(Focus where);
    void fieldChanged();
    void setQuery(const buffer::SearchQuery& query);
    bool runRowCommand(std::string_view name);
    std::string summary() const;
    double visibleRows() const; // with a part of one, maybe
    double scroll() const;      // as far as there are rows for
    void revealSelected();
    ui::Rect rowRect(size_t row) const;
    std::optional<size_t> rowAt(float x, float y) const;
    void setHover(std::optional<size_t> row);
    Result<void> drawRow(render::DrawList& list, size_t row, uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    FolderSearch& search;
    FolderReplace& replace;
    Host host;
    SearchViewStyle style;
    TextField* queryField;
    TextField* replacementField;
    TextButtons buttons;
    bool replaces = false; // the second field is there
    Focus focus = Focus::Query;
    ui::Rect summaryRect;
    ui::Rect rowsRect;
    double scrollRow = 0; // the one at the top
    std::optional<size_t> hover;
    mutable buffer::QueryCheck check;
};

} // namespace osmium::editor
