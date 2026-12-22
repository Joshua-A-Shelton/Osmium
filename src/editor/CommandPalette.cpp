#include "editor/CommandPalette.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
constexpr float rowPadding = 1.0f; // columns, on both sides

} // namespace

CommandPalette::CommandPalette(TextPainter& textPainter, const Theme& colors, std::vector<PaletteEntry> entries,
                               CommandPaletteStyle paletteStyle)
    : painter(textPainter), theme(colors), style(paletteStyle), paletteList(std::move(entries)),
      textField(&add(std::make_unique<TextField>(textPainter, colors, "Type to find a command")))
{
    textField->setOnChanged([this] { fieldChanged(); });
}

void CommandPalette::fieldChanged()
{
    if (std::string typed = textField->text(); typed != query) // not just the caret
    {
        query = std::move(typed);
        paletteList.setQuery(query);
        firstRow = 0;
        hover.reset();
        pressed.reset(); // the rows are others now
        requestLayout(); // it's as tall as its rows
    }
    if (onFieldChanged)
    {
        onFieldChanged();
    }
}

LineMetrics CommandPalette::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

float CommandPalette::padding() const
{
    return std::round(style.padding * displayScale());
}

void CommandPalette::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

// --- Layout -----------------------------------------------------------------------

ui::Rect CommandPalette::overlayRect(const ui::Rect& window) const
{
    float scale = displayScale();
    float width = std::round(std::min(style.width * scale, window.width - 2.0f * padding()));
    float top = std::round(std::min(style.top * scale, window.height * 0.1f));
    // As tall as its rows, or one for "no matching command", up to the
    // limit and what the window has room for.
    float rowHeight = metrics().lineHeight;
    float fixed = 3.0f * padding() + textField->naturalSize().height;
    float room = std::max(1.0f, std::floor((window.height - top - padding() - fixed) / rowHeight));
    size_t rows = std::clamp<size_t>(paletteList.rows().size(), 1, style.maxRows);
    float height = fixed + std::min(static_cast<float>(rows), room) * rowHeight;
    return {std::round(window.x + (window.width - width) / 2.0f), window.y + top, width, height};
}

void CommandPalette::layout()
{
    float inset = padding();
    place(*textField,
          {bounds().x + inset, bounds().y + inset, bounds().width - 2.0f * inset, textField->naturalSize().height});
    revealSelected();
}

size_t CommandPalette::visibleRows() const
{
    float height = bounds().height - 3.0f * padding() - textField->bounds().height;
    return static_cast<size_t>(std::max(1.0f, std::round(height / metrics().lineHeight)));
}

ui::Rect CommandPalette::rowRect(size_t row) const
{
    float height = metrics().lineHeight;
    float top = bounds().y + 2.0f * padding() + textField->bounds().height;
    return {bounds().x + padding(), top + (static_cast<float>(row) - static_cast<float>(firstRow)) * height,
            bounds().width - 2.0f * padding(), height};
}

std::optional<size_t> CommandPalette::rowAt(float x, float y) const
{
    size_t end = std::min(firstRow + visibleRows(), paletteList.rows().size());
    for (size_t row = firstRow; row < end; ++row)
    {
        if (rowRect(row).contains(x, y))
        {
            return row;
        }
    }
    return std::nullopt;
}

void CommandPalette::revealSelected()
{
    size_t visible = visibleRows();
    size_t rows = paletteList.rows().size();
    size_t selected = paletteList.selected();
    firstRow = std::clamp(firstRow, selected + 1 > visible ? selected + 1 - visible : 0, selected);
    firstRow = std::min(firstRow, rows > visible ? rows - visible : 0);
}

// --- Input ------------------------------------------------------------------------

void CommandPalette::close(std::string command)
{
    if (onClose)
    {
        onClose(std::move(command));
    }
}

bool CommandPalette::pressedOutside()
{
    close("");
    return true; // the click only closes it
}

void CommandPalette::move(long rows)
{
    paletteList.moveSelection(rows);
    revealSelected();
    requestRedraw();
}

bool CommandPalette::runCommand(std::string_view name)
{
    long page = std::max(1L, static_cast<long>(visibleRows()) - 1);
    if (name == "palette.run")
    {
        if (!paletteList.rows().empty())
        {
            close(paletteList.entryOf(paletteList.selected()).name);
        }
    }
    else if (name == "palette.close" || name == "palette.show") // its shortcut again closes it
    {
        close("");
    }
    else if (name == "palette.up" || name == "palette.down")
    {
        move(name == "palette.up" ? -1 : 1);
    }
    else if (name == "palette.pageUp" || name == "palette.pageDown")
    {
        move(name == "palette.pageUp" ? -page : page);
    }
    else
    {
        return false;
    }
    return true;
}

void CommandPalette::setHover(std::optional<size_t> row)
{
    if (row != hover)
    {
        hover = row;
        requestRedraw();
    }
}

void CommandPalette::pointerLeft()
{
    setHover(std::nullopt);
}

bool CommandPalette::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    using platform::MouseButton;
    switch (event.type)
    {
    case EventType::MouseDown:
        pressed = event.button == MouseButton::Left ? rowAt(event.x, event.y) : std::nullopt;
        return true;
    case EventType::MouseUp:
    {
        std::optional<size_t> released = std::exchange(pressed, std::nullopt);
        if (released && rowAt(event.x, event.y) == released)
        {
            close(paletteList.entryOf(*released).name);
        }
        return true;
    }
    case EventType::MouseMoved:
        setHover(rowAt(event.x, event.y));
        return true;
    case EventType::Wheel:
    {
        // Three rows a notch, whole rows at a time.
        wheelRows += event.wheelY * 3.0f;
        float whole = std::trunc(wheelRows);
        wheelRows -= whole;
        size_t rows = paletteList.rows().size();
        long last = rows > visibleRows() ? static_cast<long>(rows - visibleRows()) : 0;
        firstRow = static_cast<size_t>(std::clamp(static_cast<long>(firstRow) + static_cast<long>(whole), 0L, last));
        setHover(std::nullopt); // another row is under the pointer now
        requestRedraw();
        return true;
    }
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<void> CommandPalette::drawRow(render::DrawList& list, size_t row, uint16_t clip)
{
    LineMetrics m = metrics();
    const PaletteEntry& entry = paletteList.entryOf(row);
    ui::Rect area = rowRect(row);
    bool selected = row == paletteList.selected();
    if (selected || hover == row)
    {
        list.addRect(area.x, area.y, area.width, area.height, selected ? theme.selection : theme.hover,
                     static_cast<uint8_t>(std::round(3.0f * displayScale())), clip);
    }
    float left = std::round(area.x + rowPadding * m.advance);
    float right = area.x + area.width - rowPadding * m.advance;
    float baseline = area.y + m.baseline;
    float keysX = std::round(right - static_cast<float>(columnsOf(entry.keys, tabWidth)) * m.advance);
    if (Result<void> drawn =
            painter.drawLine(list, entry.keys, m, tabWidth, keysX, baseline, left, right, theme.mutedText, clip);
        !drawn)
    {
        return drawn;
    }

    // The title, in runs of matched and other characters.
    std::span<const size_t> matched = paletteList.rows()[row].positions;
    std::string_view title = entry.title;
    float titleRight = entry.keys.empty() ? right : keysX - m.advance;
    size_t column = 0;
    size_t next = 0; // into `matched`
    for (size_t start = 0; start < title.size();)
    {
        bool isMatched = next < matched.size() && matched[next] == start;
        size_t end = start;
        while (end < title.size() && (next < matched.size() && matched[next] == end) == isMatched)
        {
            next += isMatched ? 1 : 0;
            ++end;
        }
        std::string_view run = title.substr(start, end - start);
        float x = left + static_cast<float>(column) * m.advance;
        if (Result<void> drawn = painter.drawLine(list, run, m, tabWidth, x, baseline, left, titleRight,
                                                  isMatched ? theme.accent : theme.text, clip);
            !drawn)
        {
            return drawn;
        }
        column += columnsOf(run, tabWidth);
        start = end;
    }
    return {};
}

Result<void> CommandPalette::draw(render::DrawList& list)
{
    const ui::Rect& area = bounds();
    float border = std::max(1.0f, std::round(displayScale()));
    uint8_t radius = static_cast<uint8_t>(std::round(6.0f * displayScale()));
    list.addRect(area.x - border, area.y - border, area.width + 2.0f * border, area.height + 2.0f * border,
                 theme.border, static_cast<uint8_t>(radius + border));
    list.addRect(area.x, area.y, area.width, area.height, theme.popup, radius);
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);

    if (paletteList.rows().empty())
    {
        LineMetrics m = metrics();
        ui::Rect row = rowRect(0);
        return painter.drawLine(list, "No matching command", m, tabWidth, std::round(row.x + rowPadding * m.advance),
                                row.y + m.baseline, row.x, row.x + row.width, theme.mutedText, clip);
    }
    size_t end = std::min(firstRow + visibleRows(), paletteList.rows().size());
    for (size_t row = firstRow; row < end; ++row)
    {
        if (Result<void> drawn = drawRow(list, row, clip); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
