#pragma once

// Shows a Workspace's panes (spec §10.5): each with its tabs and text, and
// between them dividers, which can be dragged. It draws what the Workspace
// says and turns clicks into calls on it.
//
// A dragged tab can be dropped on any pane: on its tabs, to go to that
// place among them; near an edge of its text, to split it there; or in the
// middle, to go last in it.
//
// The widgets follow the model: after any change to it, sync() adds panes
// that are new, takes out ones that are gone, and updates the rest.

#include "core/Error.h"
#include "editor/TabBar.h"
#include "editor/TextPainter.h"
#include "editor/TextView.h"
#include "editor/Theme.h"
#include "editor/Workspace.h"
#include "ui/Drag.h"
#include "ui/Widget.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

class PaneArea : public ui::Widget
{
public:
    // `message` is shown while nothing is open.
    PaneArea(TextPainter& painter, const Theme& theme, Workspace& workspace, std::string message);
    ~PaneArea() override;

    void sync();
    // The focused pane's text: what should have the keyboard.
    TextView& focusedView() const;

    // For every pane's view, those made later included.
    void setStyle(const TextViewStyle& style);
    void setCaretVisible(bool visible);
    void setOnChanged(std::function<void()> callback); // as TextView's
    void setOnError(std::function<void(const Error&)> callback);

    Result<void> draw(render::DrawList& list) override;
    std::optional<ui::DropPlace> dropPlace(const ui::Drag& drag, float x, float y) const override;
    void drop(const ui::Drag& drag, float x, float y) override;

protected:
    void layout() override;

private:
    class PaneView;
    class Divider;

    // Where a dragged tab would go.
    struct Landing
    {
        uint64_t pane = 0;
        std::optional<Side> side; // a new pane there; if none, among its tabs:
        size_t index = 0;
        ui::DropPlace place;
    };
    std::optional<Landing> landing(const ui::Drag& drag, float x, float y) const;

    float dividerThickness() const;
    void rebuildDividers(const PaneLayout::Places& places);
    void dragDivider(PaneLayout::Divider divider, float position);

    TextPainter& painter;
    const Theme& theme;
    Workspace& workspace;
    std::string message;
    TextViewStyle style;
    bool caretVisible = true;
    std::function<void()> onChanged;
    std::function<void(const Error&)> onError;

    std::vector<PaneView*> paneViews; // in the order of PaneLayout::panes()
    std::vector<Divider*> dividers;   // on top of the panes
    // Taken out by sync(), which one of their own events may have led to:
    // destroyed only at the next draw().
    std::vector<std::unique_ptr<ui::Widget>> removed;
};

} // namespace osmium::editor
