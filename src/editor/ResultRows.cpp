#include "editor/ResultRows.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
// In columns.
constexpr float leftPadding = 1.0f;
constexpr float arrowWidth = 2.0f; // with the gap after it
constexpr float lineIndent = 3.0f;
constexpr float narrowestLine = 10.0f; // with less room for it, there's no word after it

} // namespace

ResultRows::ResultRows(TextPainter& textPainter, const Theme& colors, ResultList& list, Host rowsHost, Style rowsStyle)
    : painter(textPainter), theme(colors), results(list), host(std::move(rowsHost)), style(rowsStyle)
{
}

LineMetrics ResultRows::metrics(float scale) const
{
    return painter.metrics(style.fontSize * scale, style.lineSpacing);
}

void ResultRows::place(const ui::Rect& rect, float scale)
{
    area = rect;
    displayScale = scale;
}

// --- Commands ---------------------------------------------------------------------

bool ResultRows::runCommand(std::string_view name)
{
    if (!name.starts_with("results."))
    {
        return false;
    }
    if (results.rowCount() == 0)
    {
        return true;
    }
    size_t selected = results.selected();
    ResultList::Row row = results.row(selected);
    long page = std::max(1L, static_cast<long>(visibleRows()) - 1);
    long all = static_cast<long>(results.rowCount());
    if (name == "results.open")
    {
        row.line ? host.openSelected() : results.toggle(selected);
    }
    else if (name == "results.up" || name == "results.down")
    {
        results.moveSelection(name == "results.up" ? -1 : 1);
    }
    else if (name == "results.pageUp" || name == "results.pageDown")
    {
        results.moveSelection(name == "results.pageUp" ? -page : page);
    }
    else if (name == "results.first" || name == "results.last")
    {
        results.moveSelection(name == "results.first" ? -all : all);
    }
    else if (name == "results.expand")
    {
        results.isCollapsed(*row.file) ? results.toggle(selected) : results.moveSelection(row.line ? 0 : 1);
    }
    else if (name == "results.collapse")
    {
        if (row.line)
        {
            results.moveSelection(-static_cast<long>(*row.line) - 1); // to its file
        }
        else if (!results.isCollapsed(*row.file))
        {
            results.toggle(selected);
        }
    }
    else if (name == "results.remove")
    {
        results.removeSelected();
    }
    else
    {
        return false;
    }
    revealSelected();
    return true;
}

// --- Where they are -----------------------------------------------------------------

double ResultRows::visibleRows() const
{
    return static_cast<double>(area.height / metrics(displayScale).lineHeight);
}

double ResultRows::scroll() const
{
    return std::clamp(scrollRow, 0.0, std::max(0.0, static_cast<double>(results.rowCount()) - visibleRows()));
}

void ResultRows::revealSelected()
{
    double selected = static_cast<double>(results.selected());
    double lowest = std::max(0.0, selected + 1.0 - visibleRows());
    scrollRow = std::max(lowest, std::min(scroll(), selected));
    host.redraw();
}

ui::Rect ResultRows::rowRect(size_t row) const
{
    float height = metrics(displayScale).lineHeight;
    double top = std::round((static_cast<double>(row) - scroll()) * static_cast<double>(height));
    return {area.x, area.y + static_cast<float>(top), area.width, height};
}

std::optional<size_t> ResultRows::rowAt(float x, float y) const
{
    if (!area.contains(x, y))
    {
        return std::nullopt;
    }
    size_t row = static_cast<size_t>(static_cast<double>((y - area.y) / metrics(displayScale).lineHeight) + scroll());
    return row < results.rowCount() ? std::optional(row) : std::nullopt;
}

// --- The mouse --------------------------------------------------------------------

void ResultRows::setHover(std::optional<size_t> row)
{
    if (row != hover)
    {
        hover = row;
        host.redraw();
    }
}

void ResultRows::pointerLeft()
{
    setHover(std::nullopt);
}

void ResultRows::pointerAt(float x, float y)
{
    setHover(rowAt(x, y));
}

void ResultRows::press(const platform::Event& event)
{
    if (std::optional<size_t> row = rowAt(event.x, event.y); row && event.button == platform::MouseButton::Left)
    {
        results.select(*row);
        host.redraw();
        results.row(*row).line ? host.openSelected() : results.toggle(*row);
    }
}

void ResultRows::wheel(const platform::Event& event)
{
    scrollRow = scroll() + static_cast<double>(event.wheelY) * 3.0; // rows a notch
    scrollRow = scroll();
    setHover(std::nullopt);
    host.redraw();
}

// --- Drawing ----------------------------------------------------------------------

Result<void> ResultRows::drawRow(render::DrawList& list, size_t index, bool hasFocus, uint16_t clip)
{
    LineMetrics m = metrics(displayScale);
    ResultList::Row row = results.row(index);
    ui::Rect rect = rowRect(index);
    bool selected = index == results.selected();
    if (selected || hover == index)
    {
        // Without the focus, the selected row is marked less.
        list.addRect(rect.x, rect.y, rect.width, rect.height, selected && hasFocus ? theme.selection : theme.hover, 0,
                     clip);
    }
    float right = rect.x + rect.width;
    float baseline = rect.y + m.baseline;
    float x = std::round(rect.x + leftPadding * m.advance);
    // Returns where it ends.
    auto drawText = [&](std::string_view text, float left, render::Color color) -> Result<float> {
        Result<void> drawn = painter.drawLine(list, text, m, tabWidth, left, baseline, rect.x, right, color, clip);
        float end = left + painter.width(text, m);
        return drawn ? Result<float>(end) : std::unexpected(drawn.error());
    };
    auto finish = [](const Result<float>& drawn) {
        return drawn ? Result<void>() : std::unexpected(drawn.error());
    };
    if (!row.line)
    {
        std::string_view path = results.nameOf(*row.file);
        size_t name = path.rfind('/') + 1; // 0 if there's none
        Result<float> end = drawText(results.isCollapsed(*row.file) ? "▸" : "▾", x, theme.mutedText);
        if (end)
        {
            end = drawText(path.substr(name), x + arrowWidth * m.advance, theme.text);
        }
        if (end)
        {
            end = drawText(std::to_string(row.file->matches.size()), *end + m.advance, theme.accent);
        }
        if (end && name > 0)
        {
            end = drawText(path.substr(0, name - 1), *end + m.advance, theme.mutedText);
        }
        return finish(end);
    }

    if (std::string_view word = results.wordFor(row); !word.empty())
    {
        // The line ends before it.
        float width = painter.width(word, m);
        float wordX = std::round(right - width - leftPadding * m.advance);
        if (wordX > x + (lineIndent + narrowestLine) * m.advance)
        {
            if (Result<float> drawn = drawText(word, wordX, theme.mutedText); !drawn)
            {
                return finish(drawn);
            }
            right = wordX - m.advance;
            clip = list.addClip(rect.x, area.y, right - rect.x, area.height);
        }
    }
    const project::FoundLine& line = row.file->lines[*row.line];
    std::string_view text = row.file->textOf(*row.line);
    Result<float> end = drawText(std::to_string(line.number + 1), x + lineIndent * m.advance, theme.faintText);
    if (!end)
    {
        return finish(end);
    }
    x = *end + m.advance;
    if (line.isCut)
    {
        if (end = drawText("…", x, theme.faintText); !end)
        {
            return finish(end);
        }
        x = *end;
    }
    for (const buffer::TextRange& match : row.file->matchesOf(*row.line))
    {
        size_t start = match.start - line.offset;
        size_t matchEnd = std::min(match.end - line.offset, text.size()); // it may go on in the next line
        if (start > text.size())
        {
            break; // in the part that isn't shown
        }
        float x0 = x + painter.width(text.substr(0, start), m);
        float x1 = x + painter.width(text.substr(0, matchEnd), m);
        if (x0 >= right)
        {
            break;
        }
        x1 = std::max(x1, x0 + std::round(2.0f * displayScale)); // it may be empty
        list.addRect(x0, rect.y, x1 - x0, rect.height, theme.match, 0, clip);
    }
    return finish(drawText(text, x, theme.text));
}

Result<void> ResultRows::draw(render::DrawList& list, bool hasFocus)
{
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    double top = scroll();
    size_t end = std::min(static_cast<size_t>(std::ceil(top + visibleRows())), results.rowCount());
    for (size_t row = static_cast<size_t>(top); row < end; ++row)
    {
        if (Result<void> drawn = drawRow(list, row, hasFocus, clip); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
