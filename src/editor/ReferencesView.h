#pragma once

// The References panel (spec §8.1): where a name is used, by file. The rows
// are the ReferenceList's; the keys are commands ("results.", as in the Search
// panel).

#include "core/Error.h"
#include "editor/PanelWidgets.h"
#include "editor/ReferenceList.h"
#include "editor/ResultRows.h"
#include "editor/TextPainter.h"
#include "editor/Theme.h"
#include "ui/Widget.h"

#include <functional>
#include <string_view>

namespace osmium::editor {

class ReferencesView : public Panel
{
public:
    struct Host
    {
        std::function<void()> focused; // it was given the keyboard
        std::function<void()> leave;   // it should give that back to the text
        std::function<void()> openSelected;
    };

    ReferencesView(TextPainter& painter, const Theme& theme, ReferenceList& references, Host host);

    void listChanged(); // there's something new in it
    // Selects the first line of a new list.
    void selectFirst();
    // Opens the next line, or the previous one.
    void openNext(bool forward);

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
    void layout() override;
    void displayScaleChanged() override;

private:
    LineMetrics metrics() const
    {
        return rows.metrics(displayScale());
    }

    TextPainter& painter;
    const Theme& theme;
    ReferenceList& references;
    Host host;
    ResultRows rows;
};

} // namespace osmium::editor
