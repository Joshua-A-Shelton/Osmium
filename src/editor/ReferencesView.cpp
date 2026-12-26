#include "editor/ReferencesView.h"

#include "editor/Commands.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
constexpr float leftPadding = 1.0f; // in columns

} // namespace

ReferencesView::ReferencesView(TextPainter& textPainter, const Theme& colors, ReferenceList& list, Host viewHost)
    : painter(textPainter), theme(colors), references(list), host(std::move(viewHost)),
      rows(painter, theme, references, {.openSelected = host.openSelected, .redraw = [this] { requestRedraw(); }}, {})
{
}

std::string_view ReferencesView::keyContext() const
{
    return referencesContext;
}

void ReferencesView::focusGained()
{
    requestRedraw();
    host.focused();
}

void ReferencesView::listChanged()
{
    rows.pointerLeft(); // another row may be under the pointer now
    requestRedraw();
}

void ReferencesView::selectFirst()
{
    references.select(1); // below its file
    rows.scrollToTop();
}

void ReferencesView::openNext(bool forward)
{
    references.update();
    if (references.selectNextLine(forward))
    {
        rows.revealSelected();
        host.openSelected();
    }
}

bool ReferencesView::runCommand(std::string_view name)
{
    if (name == "references.leave")
    {
        host.leave();
        return true;
    }
    references.update();
    return rows.runCommand(name);
}

void ReferencesView::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

void ReferencesView::layout()
{
    const ui::Rect& area = bounds();
    float top = std::min(metrics().lineHeight, area.height);
    rows.place({area.x, area.y + top, area.width, area.height - top}, displayScale());
}

void ReferencesView::pointerLeft()
{
    rows.pointerLeft();
}

bool ReferencesView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    references.update();
    switch (event.type)
    {
    case EventType::MouseDown:
        rows.press(event);
        return true;
    case EventType::MouseUp:
        return true;
    case EventType::MouseMoved:
        rows.pointerAt(event.x, event.y);
        return true;
    case EventType::Wheel:
        rows.wheel(event);
        return true;
    default:
        return false;
    }
}

Result<void> ReferencesView::draw(render::DrawList& list)
{
    references.update(); // so that what's drawn is still there
    const ui::Rect& area = bounds();
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    LineMetrics m = metrics();
    Result<void> drawn =
        painter.drawLine(list, references.summary(), m, tabWidth, std::round(area.x + leftPadding * m.advance),
                         area.y + m.baseline, area.x, area.x + area.width, theme.mutedText, clip);
    return drawn ? rows.draw(list, hasFocus()) : drawn;
}

} // namespace osmium::editor
