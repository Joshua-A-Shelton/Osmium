#pragma once

// The Problems panel (spec §8.1): what the language servers have reported, by
// file. Only the rows in view are drawn. The rows are the ProblemList's; the
// keys are commands ("results.", as in the Search panel).

#include "core/Error.h"
#include "editor/PanelWidgets.h"
#include "editor/ProblemList.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string_view>

namespace osmium::editor {

// Sizes; the colors are the Theme's.
struct ProblemsViewStyle
{
    float fontSize = 13.0f;   // in logical units: multiplied by the display scale
    float lineSpacing = 1.7f; // a row's height, as a multiple of the font size
};

class ProblemsView : public Panel
{
public:
    struct Host
    {
        std::function<void()> focused; // it was given the keyboard
        std::function<void()> leave;   // it should give that back to the text
        std::function<void()> openSelected;
        std::function<std::filesystem::path()> folder; // that's open, or empty: paths are shown from there
    };

    ProblemsView(TextPainter& painter, const Theme& theme, ProblemList& problems, Host host,
                 ProblemsViewStyle style = {});

    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override;
    void pointerLeft() override;
    bool takesFocus() const override
    {
        return true;
    }
    void focusGained() override;

protected:
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const;
    double visibleRows() const; // with a part of one, maybe
    double scroll() const;      // as far as there are rows for
    void revealSelected();
    void openOrToggle();
    std::optional<size_t> rowAt(float x, float y) const;
    void setHover(std::optional<size_t> row);
    Result<void> drawRow(render::DrawList& list, size_t row, uint16_t clip);

    TextPainter& painter;
    const Theme& theme;
    ProblemList& problems;
    Host host;
    ProblemsViewStyle style;
    double scrollRow = 0; // the one at the top
    std::optional<size_t> hover;
};

} // namespace osmium::editor
