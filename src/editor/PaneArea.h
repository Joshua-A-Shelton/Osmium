#pragma once

// Shows a Workspace's panes (spec §10.5): each with its tabs and text, and
// between them dividers, which can be dragged. It draws what the Workspace
// says and turns clicks into calls on it.
//
// The widgets follow the model: after any change to it, sync() adds panes
// that are new, takes out ones that are gone, and updates the rest.

#include "core/Error.h"
#include "editor/TabBar.h"
#include "editor/TextPainter.h"
#include "editor/TextView.h"
#include "editor/Theme.h"
#include "editor/Workspace.h"
#include "ui/Widget.h"

#include <cstdint>
#include <functional>
#include <memory>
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

protected:
    void layout() override;

private:
    class PaneView;
    class Divider;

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
