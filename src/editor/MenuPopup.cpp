#include "editor/MenuPopup.h"

#include "editor/Document.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
constexpr float rowPadding = 1.5f; // columns, on both sides
constexpr float keysGap = 4.0f;    // columns between the longest title and the shortcuts

} // namespace

MenuPopup::MenuPopup(TextPainter& textPainter, const Theme& colors, std::vector<MenuRow> menuRows,
                     const ui::Rect& below, MenuPopupStyle popupStyle)
    : painter(textPainter), theme(colors), style(popupStyle), rows(std::move(menuRows)), anchor(below)
{
}

LineMetrics MenuPopup::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

float MenuPopup::padding() const
{
    return std::round(style.padding * displayScale());
}

void MenuPopup::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

// --- Layout -----------------------------------------------------------------------

float MenuPopup::rowHeight(const MenuRow& row) const
{
    return row.kind == MenuRow::Kind::Line ? std::round(style.separatorHeight * displayScale()) : metrics().lineHeight;
}

float MenuPopup::contentHeight() const
{
    float height = 0;
    for (const MenuRow& row : rows)
    {
        height += rowHeight(row);
    }
    return height;
}

ui::Rect MenuPopup::overlayRect(const ui::Rect& window) const
{
    size_t titles = 0;
    size_t keys = 0;
    for (const MenuRow& row : rows)
    {
        titles = std::max(titles, columnsOf(row.title, tabWidth));
        keys = std::max(keys, columnsOf(row.keys, tabWidth));
    }
    float columns = static_cast<float>(titles + keys) + (keys > 0 ? keysGap : 0) + 2.0f * rowPadding;
    float width = std::min(std::round(columns * metrics().advance) + 2.0f * padding(), window.width);
    float wanted = contentHeight() + 2.0f * padding();
    float top = anchor.y + anchor.height;
    float room = std::max(0.0f, window.y + window.height - top - padding());
    float height = std::min(wanted, room);
    float roomAbove = anchor.y - window.y - padding();
    if (wanted > room && roomAbove > room)
    {
        height = std::min(wanted, roomAbove);
        top = anchor.y - height;
    }
    float x = std::clamp(anchor.x, window.x, window.x + window.width - width);
    return {std::round(x), std::round(top), width, std::floor(height)};
}

void MenuPopup::layout()
{
    clampScroll();
}

void MenuPopup::clampScroll()
{
    float most = std::max(0.0f, contentHeight() + 2.0f * padding() - bounds().height);
    scroll = std::round(std::clamp(scroll, 0.0f, most));
}

ui::Rect MenuPopup::rowRect(size_t row) const
{
    float y = bounds().y + padding() - scroll;
    for (size_t i = 0; i < row; ++i)
    {
        y += rowHeight(rows[i]);
    }
    return {bounds().x + padding(), y, bounds().width - 2.0f * padding(), rowHeight(rows[row])};
}

std::optional<size_t> MenuPopup::commandAt(float x, float y) const
{
    for (size_t row = 0; bounds().contains(x, y) && row < rows.size(); ++row)
    {
        if (rowRect(row).contains(x, y))
        {
            return rows[row].kind == MenuRow::Kind::Command ? std::optional(row) : std::nullopt;
        }
    }
    return std::nullopt;
}

// --- Input ------------------------------------------------------------------------

void MenuPopup::close(std::string command)
{
    if (onClose)
    {
        onClose(std::move(command));
    }
}

bool MenuPopup::pressedOutside()
{
    close("");
    return true; // the click only closes it
}

void MenuPopup::select(std::optional<size_t> row)
{
    if (row != selected)
    {
        selected = row;
        requestRedraw();
    }
}

void MenuPopup::selectFirst()
{
    select(nextCommandRow(rows, std::nullopt, true));
}

bool MenuPopup::runCommand(std::string_view name)
{
    if (name == "menu.run")
    {
        if (selected)
        {
            close(rows[*selected].command);
        }
    }
    else if (name == "menu.close" || name == "menu.open") // its shortcut again closes it
    {
        close("");
    }
    else if (name == "menu.up" || name == "menu.down")
    {
        select(nextCommandRow(rows, selected, name == "menu.down"));
        if (selected) // in sight, the heading or line above the first included
        {
            ui::Rect row = rowRect(*selected);
            float top = *selected == nextCommandRow(rows, std::nullopt, true) ? row.y - scroll : row.y;
            scroll += std::max(0.0f, row.y + row.height + padding() - (bounds().y + bounds().height));
            scroll -= std::max(0.0f, bounds().y + padding() - top);
            clampScroll();
        }
    }
    else if (name == "menu.left" || name == "menu.right")
    {
        if (onSideways)
        {
            onSideways(name == "menu.left" ? -1 : 1);
        }
    }
    else
    {
        return false;
    }
    return true;
}

void MenuPopup::pointerLeft()
{
    select(std::nullopt);
}

bool MenuPopup::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    using platform::MouseButton;
    switch (event.type)
    {
    case EventType::MouseDown:
        pressed = event.button == MouseButton::Left ? commandAt(event.x, event.y) : std::nullopt;
        return true;
    case EventType::MouseUp:
    {
        std::optional<size_t> released = std::exchange(pressed, std::nullopt);
        if (released && commandAt(event.x, event.y) == released)
        {
            close(rows[*released].command);
        }
        return true;
    }
    case EventType::MouseMoved:
        select(commandAt(event.x, event.y));
        return true;
    case EventType::Wheel:
        scroll += std::round(event.wheelY * 3.0f * metrics().lineHeight);
        clampScroll();
        select(std::nullopt); // another row is under the pointer now
        requestRedraw();
        return true;
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<void> MenuPopup::draw(render::DrawList& list)
{
    const ui::Rect& area = bounds();
    LineMetrics m = metrics();
    float border = std::max(1.0f, std::round(displayScale()));
    uint8_t radius = static_cast<uint8_t>(std::round(4.0f * displayScale()));
    list.addRect(area.x - border, area.y - border, area.width + 2.0f * border, area.height + 2.0f * border,
                 theme.border, static_cast<uint8_t>(radius + border));
    list.addRect(area.x, area.y, area.width, area.height, theme.popup, radius);
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);

    for (size_t i = 0; i < rows.size(); ++i)
    {
        const MenuRow& row = rows[i];
        ui::Rect r = rowRect(i);
        if (r.y + r.height <= area.y || r.y >= area.y + area.height)
        {
            continue;
        }
        if (row.kind == MenuRow::Kind::Line)
        {
            list.addRect(r.x, std::round(r.y + (r.height - border) / 2.0f), r.width, border, theme.border, 0, clip);
            continue;
        }
        if (selected == i)
        {
            list.addRect(r.x, r.y, r.width, r.height, theme.selection,
                         static_cast<uint8_t>(std::round(3.0f * displayScale())), clip);
        }
        float left = std::round(r.x + rowPadding * m.advance);
        float right = r.x + r.width - rowPadding * m.advance;
        float keysX = std::round(right - static_cast<float>(columnsOf(row.keys, tabWidth)) * m.advance);
        float baseline = r.y + m.baseline;
        render::Color color = row.kind == MenuRow::Kind::Heading ? theme.faintText : theme.text;
        Result<void> drawn = painter.drawLine(list, row.keys, m, tabWidth, keysX, baseline, left, right,
                                              theme.mutedText, clip);
        if (drawn)
        {
            drawn = painter.drawLine(list, row.title, m, tabWidth, left, baseline, left,
                                     row.keys.empty() ? right : keysX - m.advance, color, clip);
        }
        if (!drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
