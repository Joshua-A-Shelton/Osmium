#include "editor/ProblemsView.h"

#include "core/File.h"
#include "editor/Commands.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
// In columns.
constexpr float leftPadding = 1.0f;
constexpr float arrowWidth = 2.0f; // with the gap after it
constexpr float placeWidth = 9.0f; // of "1234:56"

} // namespace

ProblemsView::ProblemsView(TextPainter& textPainter, const Theme& colors, ProblemList& problemList, Host viewHost,
                           ProblemsViewStyle viewStyle)
    : painter(textPainter), theme(colors), problems(problemList), host(std::move(viewHost)), style(viewStyle)
{
}

std::string_view ProblemsView::keyContext() const
{
    return problemsContext;
}

void ProblemsView::focusGained()
{
    requestRedraw();
    host.focused();
}

// --- Commands ---------------------------------------------------------------------

void ProblemsView::openOrToggle()
{
    size_t selected = problems.selected();
    problems.row(selected).problem ? host.openSelected() : problems.toggle(selected);
}

bool ProblemsView::runCommand(std::string_view name)
{
    if (name == "problems.leave")
    {
        host.leave();
        return true;
    }
    if (!name.starts_with("results."))
    {
        return false;
    }
    problems.update();
    if (problems.rowCount() == 0)
    {
        return true;
    }
    size_t selected = problems.selected();
    ProblemList::Row row = problems.row(selected);
    long page = std::max(1L, static_cast<long>(visibleRows()) - 1);
    long all = static_cast<long>(problems.rowCount());
    if (name == "results.open")
    {
        openOrToggle();
    }
    else if (name == "results.up" || name == "results.down")
    {
        problems.moveSelection(name == "results.up" ? -1 : 1);
    }
    else if (name == "results.pageUp" || name == "results.pageDown")
    {
        problems.moveSelection(name == "results.pageUp" ? -page : page);
    }
    else if (name == "results.first" || name == "results.last")
    {
        problems.moveSelection(name == "results.first" ? -all : all);
    }
    else if (name == "results.expand")
    {
        problems.isCollapsed(*row.file) ? problems.toggle(selected) : problems.moveSelection(row.problem ? 0 : 1);
    }
    else if (name == "results.collapse")
    {
        if (row.problem)
        {
            problems.select(problems.rowOfFile(selected));
        }
        else if (!problems.isCollapsed(*row.file))
        {
            problems.toggle(selected);
        }
    }
    else
    {
        return false;
    }
    revealSelected();
    return true;
}

// --- Rows -------------------------------------------------------------------------

LineMetrics ProblemsView::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

void ProblemsView::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

double ProblemsView::visibleRows() const
{
    return static_cast<double>(bounds().height / metrics().lineHeight);
}

double ProblemsView::scroll() const
{
    return std::clamp(scrollRow, 0.0, std::max(0.0, static_cast<double>(problems.rowCount()) - visibleRows()));
}

void ProblemsView::revealSelected()
{
    double selected = static_cast<double>(problems.selected());
    double lowest = std::max(0.0, selected + 1.0 - visibleRows());
    scrollRow = std::max(lowest, std::min(scroll(), selected));
    requestRedraw();
}

std::optional<size_t> ProblemsView::rowAt(float x, float y) const
{
    if (!bounds().contains(x, y))
    {
        return std::nullopt;
    }
    size_t row = static_cast<size_t>(static_cast<double>((y - bounds().y) / metrics().lineHeight) + scroll());
    return row < problems.rowCount() ? std::optional(row) : std::nullopt;
}

// --- The mouse --------------------------------------------------------------------

void ProblemsView::setHover(std::optional<size_t> row)
{
    if (row != hover)
    {
        hover = row;
        requestRedraw();
    }
}

void ProblemsView::pointerLeft()
{
    setHover(std::nullopt);
}

bool ProblemsView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    problems.update();
    switch (event.type)
    {
    case EventType::MouseDown:
        if (std::optional<size_t> row = rowAt(event.x, event.y); row && event.button == platform::MouseButton::Left)
        {
            problems.select(*row);
            requestRedraw();
            openOrToggle();
        }
        return true;
    case EventType::MouseUp:
        return true;
    case EventType::MouseMoved:
        setHover(rowAt(event.x, event.y));
        return true;
    case EventType::Wheel:
        scrollRow = scroll() + static_cast<double>(event.wheelY) * 3.0; // rows a notch
        scrollRow = scroll();
        setHover(std::nullopt);
        requestRedraw();
        return true;
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

Result<void> ProblemsView::drawRow(render::DrawList& list, size_t index, uint16_t clip)
{
    LineMetrics m = metrics();
    ProblemList::Row row = problems.row(index);
    const ui::Rect& area = bounds();
    float top = area.y + static_cast<float>(std::round((static_cast<double>(index) - scroll()) * m.lineHeight));
    bool selected = index == problems.selected();
    if (selected || hover == index)
    {
        // Without the focus, the selected row is marked less.
        list.addRect(area.x, top, area.width, m.lineHeight, selected && hasFocus() ? theme.selection : theme.hover, 0,
                     clip);
    }
    float right = area.x + area.width;
    float x = std::round(area.x + leftPadding * m.advance);
    Result<void> drawn;
    // Goes on where the one before ended.
    auto drawText = [&](std::string_view text, render::Color color) {
        if (drawn)
        {
            drawn = painter.drawLine(list, text, m, tabWidth, x, top + m.baseline, area.x, right, color, clip);
            x += painter.width(text, m) + m.advance;
        }
    };
    const Buffer& buffer = row.file->buffer;
    if (!row.problem)
    {
        std::filesystem::path folder = host.folder();
        std::filesystem::path path = buffer.path().parent_path();
        if (!folder.empty() && isWithin(path, folder))
        {
            path = path.lexically_relative(folder);
        }
        float textX = x + arrowWidth * m.advance;
        drawText(problems.isCollapsed(*row.file) ? "▸" : "▾", theme.mutedText);
        x = textX;
        drawText(pathText(buffer.path().filename()), theme.text);
        drawText(std::to_string(row.file->problems.all().size()), theme.accent);
        if (path != ".")
        {
            drawText(pathText(path), theme.mutedText);
        }
        return drawn;
    }

    const Problem& problem = *row.problem;
    x += arrowWidth * m.advance;
    float size = std::round(m.advance);
    render::Color color = problem.isHint()                              ? theme.faintText
                          : problem.severity == lsp::Severity::Warning ? theme.warning
                                                                       : theme.error;
    list.addRect(x, std::round(top + (m.lineHeight - size) / 2.0f), size, size, color,
                 static_cast<uint8_t>(size / 2.0f), clip);
    x = std::round(x + 2.0f * m.advance);
    float messageX = x + placeWidth * m.advance;
    size_t line = buffer.text().lineOf(problem.range.start);
    drawText(std::format("{}:{}", line + 1, buffer.columnOf(problem.range.start) + 1), theme.faintText);
    x = std::max(x, messageX);
    // The first line of the message; the text's own box has it all.
    drawText(std::string_view(problem.message).substr(0, problem.message.find('\n')),
             problem.isHint() ? theme.mutedText : theme.text);
    drawText(problem.source, theme.faintText);
    return drawn;
}

Result<void> ProblemsView::draw(render::DrawList& list)
{
    problems.update(); // so that what's drawn is still there
    const ui::Rect& area = bounds();
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    if (problems.rowCount() == 0)
    {
        LineMetrics m = metrics();
        return painter.drawLine(list, "No problems", m, tabWidth, std::round(area.x + leftPadding * m.advance),
                                area.y + m.baseline, area.x, area.x + area.width, theme.mutedText, clip);
    }
    double top = scroll();
    size_t end = std::min(static_cast<size_t>(std::ceil(top + visibleRows())), problems.rowCount());
    for (size_t row = static_cast<size_t>(top); row < end; ++row)
    {
        if (Result<void> drawn = drawRow(list, row, clip); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
