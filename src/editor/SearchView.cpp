#include "editor/SearchView.h"

#include "editor/Commands.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4;
// In columns.
constexpr float leftPadding = 1.0f;
constexpr float arrowWidth = 2.0f; // with the gap after it
constexpr float lineIndent = 3.0f;

constexpr std::string_view noFolder = "Ctrl+K Ctrl+O to open a folder";

} // namespace

SearchView::SearchView(TextPainter& textPainter, const Theme& colors, FolderSearch& folderSearch,
                       FolderReplace& folderReplace, Host viewHost, SearchViewStyle viewStyle)
    : painter(textPainter), theme(colors), search(folderSearch), replace(folderReplace), host(std::move(viewHost)),
      style(viewStyle)
{
    TextFieldStyle fieldStyle = {.fontSize = style.fontSize, .lineSpacing = style.fieldSpacing};
    queryField = &add(std::make_unique<TextField>(painter, theme, "Find in files", fieldStyle));
    replacementField = &add(std::make_unique<TextField>(painter, theme, "Replace with", fieldStyle));
    for (auto [field, which] : {std::pair(queryField, Focus::Query), std::pair(replacementField, Focus::Replacement)})
    {
        field->setOnChanged([this] { fieldChanged(); });
        field->setOnError([this](const Error& error) { host.failed(error); });
        field->setOnFocused([this, which] {
            focus = which;
            host.focused();
        });
    }
}

TextField* SearchView::openField() const
{
    return focus == Focus::Rows ? nullptr : focus == Focus::Query ? queryField : replacementField;
}

std::string_view SearchView::keyContext() const
{
    return focus == Focus::Rows ? resultsContext : searchContext;
}

void SearchView::focusGained()
{
    focus = Focus::Rows;
    requestRedraw();
    host.focused();
}

void SearchView::setFocus(Focus where)
{
    focus = where;
    if (TextField* field = openField())
    {
        field->select(0, field->text().size());
    }
    requestLayout();
    host.changed(); // which gives it the keyboard
}

void SearchView::open(bool withReplacement, const std::optional<std::string>& text)
{
    replaces = replaces || withReplacement;
    if (text)
    {
        queryField->setText(search.query().isRegex ? regexEscaped(*text) : *text);
    }
    search.listAgain(); // there may be new files since the last time
    fieldChanged();
    setFocus(Focus::Query);
}

void SearchView::searchChanged()
{
    setHover(std::nullopt); // another row may be under the pointer now
    requestLayout();
}

void SearchView::setQuery(const buffer::SearchQuery& query)
{
    if (query != search.query())
    {
        scrollRow = 0;
        search.setQuery(query);
        requestLayout();
    }
}

void SearchView::fieldChanged()
{
    buffer::SearchQuery query = search.query();
    query.text = queryField->text();
    setQuery(query);
    host.changed();
}

// --- Commands ---------------------------------------------------------------------

bool SearchView::runCommand(std::string_view name)
{
    if (name.starts_with("results."))
    {
        return runRowCommand(name);
    }
    if (name == "search.run")
    {
        search.listAgain();
        search.start();
    }
    else if (name == "search.matchCase" || name == "search.wholeWords" || name == "search.regex")
    {
        buffer::SearchQuery query = search.query();
        bool& option = name == "search.matchCase"    ? query.matchCase
                       : name == "search.wholeWords" ? query.wholeWords
                                                     : query.isRegex;
        option = !option;
        setQuery(query);
    }
    else if (name == "search.toggleReplace")
    {
        replaces = !replaces;
        setFocus(replaces ? Focus::Replacement : Focus::Query);
    }
    else if (name == "search.otherField")
    {
        setFocus(focus == Focus::Query && replaces ? Focus::Replacement : Focus::Query);
    }
    else if (name == "search.toResults")
    {
        if (search.rowCount() > 0)
        {
            setFocus(Focus::Rows);
            revealSelected();
        }
    }
    else if (name == "search.leave")
    {
        host.leave();
    }
    else if (name == "search.replaceAll")
    {
        if (!replaces)
        {
            replaces = true; // what it's replaced with should be seen first
            setFocus(Focus::Replacement);
        }
        else if (search.isReady())
        {
            replace.replaceAll(search.results(), replacementField->text());
        }
    }
    else if (name == "search.undoReplace")
    {
        replace.undo();
    }
    else if (name == "search.next" || name == "search.previous")
    {
        if (search.selectNextLine(name == "search.next"))
        {
            revealSelected();
            host.openSelected();
        }
    }
    else
    {
        return false;
    }
    return true;
}

bool SearchView::runRowCommand(std::string_view name)
{
    if (search.rowCount() == 0)
    {
        return true;
    }
    size_t selected = search.selected();
    FolderSearch::Row row = search.row(selected);
    long page = std::max(1L, static_cast<long>(visibleRows()) - 1);
    long all = static_cast<long>(search.rowCount());
    if (name == "results.up" && selected == 0)
    {
        setFocus(replaces ? Focus::Replacement : Focus::Query);
        return true;
    }
    if (name == "results.open")
    {
        row.line ? host.openSelected() : search.toggle(selected);
    }
    else if (name == "results.up" || name == "results.down")
    {
        search.moveSelection(name == "results.up" ? -1 : 1);
    }
    else if (name == "results.pageUp" || name == "results.pageDown")
    {
        search.moveSelection(name == "results.pageUp" ? -page : page);
    }
    else if (name == "results.first" || name == "results.last")
    {
        search.moveSelection(name == "results.first" ? -all : all);
    }
    else if (name == "results.expand")
    {
        search.isCollapsed(*row.file) ? search.toggle(selected) : search.moveSelection(row.line ? 0 : 1);
    }
    else if (name == "results.collapse")
    {
        if (row.line)
        {
            search.moveSelection(-static_cast<long>(*row.line) - 1); // to its file
        }
        else if (!search.isCollapsed(*row.file))
        {
            search.toggle(selected);
        }
    }
    else if (name == "results.remove")
    {
        search.removeSelected();
    }
    else
    {
        return false;
    }
    revealSelected();
    return true;
}

// --- Layout -----------------------------------------------------------------------

LineMetrics SearchView::rowMetrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

LineMetrics SearchView::fieldMetrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.fieldSpacing);
}

void SearchView::displayScaleChanged()
{
    painter.preloadAscii(rowMetrics().pixelSize);
}

void SearchView::layout()
{
    LineMetrics m = fieldMetrics();
    float padding = std::round(style.padding * displayScale());
    const ui::Rect& area = bounds();
    float right = area.x + area.width - padding;
    float y = area.y + padding;
    buttons.clear();

    std::string_view fold = replaces ? "▾" : "▸";
    float left = area.x + padding;
    buttons.add("search.toggleReplace", fold, {left, y, TextButtons::widthOf(fold, painter, m), m.lineHeight});
    float fieldLeft = left + TextButtons::widthOf(fold, painter, m) + padding;
    float fieldWidth = std::max(0.0f, right - fieldLeft);
    place(*queryField, {fieldLeft, y, fieldWidth, m.lineHeight});
    y += m.lineHeight + padding;
    if (replaces)
    {
        place(*replacementField, {fieldLeft, y, fieldWidth, m.lineHeight});
        y += m.lineHeight + padding;
    }
    else
    {
        place(*replacementField, {});
    }

    float x = fieldLeft;
    auto addButton = [&](std::string_view command, std::string_view label, bool isOn) {
        float width = TextButtons::widthOf(label, painter, m);
        if (x + width <= right)
        {
            buttons.add(command, label, {x, y, width, m.lineHeight}, isOn);
            x += width + padding;
        }
    };
    addButton("search.matchCase", "Aa", search.query().matchCase);
    addButton("search.wholeWords", "Word", search.query().wholeWords);
    addButton("search.regex", ".*", search.query().isRegex);
    if (replaces)
    {
        addButton("search.replaceAll", "Replace All", false);
    }
    y += m.lineHeight + padding;

    float summaryRight = right;
    if (replace.canUndo())
    {
        float width = TextButtons::widthOf("Undo", painter, m);
        summaryRight -= width;
        buttons.add("search.undoReplace", "Undo", {summaryRight, y, width, m.lineHeight});
    }
    summaryRect = {area.x, y, std::max(0.0f, summaryRight - area.x), m.lineHeight};
    y += m.lineHeight;
    rowsRect = {area.x, y, area.width, std::max(0.0f, area.y + area.height - y)};
}

double SearchView::visibleRows() const
{
    return static_cast<double>(rowsRect.height / rowMetrics().lineHeight);
}

double SearchView::scroll() const
{
    return std::clamp(scrollRow, 0.0, std::max(0.0, static_cast<double>(search.rowCount()) - visibleRows()));
}

void SearchView::revealSelected()
{
    double selected = static_cast<double>(search.selected());
    double lowest = std::max(0.0, selected + 1.0 - visibleRows());
    scrollRow = std::max(lowest, std::min(scroll(), selected));
    requestRedraw();
}

ui::Rect SearchView::rowRect(size_t row) const
{
    float height = rowMetrics().lineHeight;
    double top = std::round((static_cast<double>(row) - scroll()) * static_cast<double>(height));
    return {rowsRect.x, rowsRect.y + static_cast<float>(top), rowsRect.width, height};
}

std::optional<size_t> SearchView::rowAt(float x, float y) const
{
    if (!rowsRect.contains(x, y))
    {
        return std::nullopt;
    }
    size_t row = static_cast<size_t>(static_cast<double>((y - rowsRect.y) / rowMetrics().lineHeight) + scroll());
    return row < search.rowCount() ? std::optional(row) : std::nullopt;
}

// --- Input ------------------------------------------------------------------------

void SearchView::setHover(std::optional<size_t> row)
{
    if (row != hover)
    {
        hover = row;
        requestRedraw();
    }
}

void SearchView::pointerLeft()
{
    setHover(std::nullopt);
    if (buttons.pointerLeft())
    {
        requestRedraw();
    }
}

bool SearchView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    switch (event.type)
    {
    case EventType::MouseDown:
        buttons.press(event);
        if (std::optional<size_t> row = rowAt(event.x, event.y); row && event.button == platform::MouseButton::Left)
        {
            search.select(*row);
            search.row(*row).line ? host.openSelected() : search.toggle(*row);
        }
        return true;
    case EventType::MouseUp:
        if (std::string_view command = buttons.release(event); !command.empty())
        {
            runCommand(command);
        }
        // The press gave the rows the keyboard. They only keep it if it was
        // on them.
        if (focus == Focus::Rows && !rowsRect.contains(event.x, event.y))
        {
            setFocus(Focus::Query);
        }
        return true;
    case EventType::MouseMoved:
        setHover(rowAt(event.x, event.y));
        if (buttons.pointerAt(event.x, event.y))
        {
            requestRedraw();
        }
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

std::string SearchView::summary() const
{
    if (!search.hasFolder())
    {
        return std::string(noFolder);
    }
    if (search.query().text.empty())
    {
        return "";
    }
    if (const std::string& problem = check.problem(search.query()); !problem.empty())
    {
        return sentence(problem);
    }
    const FolderSearch::Results& results = search.results();
    if (!search.isReady() && (results.found.empty() || results.query != search.query()))
    {
        return "Searching…";
    }
    std::string text = results.found.empty()
                           ? "Not found"
                           : std::format("{}{} in {} {}", results.matchCount, results.isCut ? "+" : "",
                                         results.found.size(), results.found.size() == 1 ? "file" : "files");
    if (!search.isReady())
    {
        text += "…";
    }
    if (results.missed > 0)
    {
        text += std::format(" ({} not read)", results.missed);
    }
    return text;
}

Result<void> SearchView::drawRow(render::DrawList& list, size_t index, uint16_t clip)
{
    LineMetrics m = rowMetrics();
    FolderSearch::Row row = search.row(index);
    ui::Rect area = rowRect(index);
    bool selected = index == search.selected();
    if (selected || hover == index)
    {
        // Without the focus, the selected row is marked less.
        list.addRect(area.x, area.y, area.width, area.height, selected && hasFocus() ? theme.selection : theme.hover, 0,
                     clip);
    }
    float right = area.x + area.width;
    float baseline = area.y + m.baseline;
    float x = std::round(area.x + leftPadding * m.advance);
    // Returns where it ends.
    auto drawText = [&](std::string_view text, float left, render::Color color) -> Result<float> {
        Result<void> drawn = painter.drawLine(list, text, m, tabWidth, left, baseline, area.x, right, color, clip);
        float end = left + painter.width(text, m);
        return drawn ? Result<float>(end) : std::unexpected(drawn.error());
    };
    auto finish = [](const Result<float>& drawn) {
        return drawn ? Result<void>() : std::unexpected(drawn.error());
    };
    if (!row.line)
    {
        std::string_view path = (*search.results().files)[row.file->index];
        size_t name = path.rfind('/') + 1; // 0 if there's none
        Result<float> end = drawText(search.isCollapsed(*row.file) ? "▸" : "▾", x, theme.mutedText);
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
    for (const TextRange& match : row.file->matchesOf(*row.line))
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
        x1 = std::max(x1, x0 + std::round(2.0f * displayScale())); // it may be empty
        list.addRect(x0, area.y, x1 - x0, area.height, theme.match, 0, clip);
    }
    return finish(drawText(text, x, theme.text));
}

Result<void> SearchView::draw(render::DrawList& list)
{
    const ui::Rect& area = bounds();
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    LineMetrics m = fieldMetrics();
    if (Result<void> drawn = buttons.draw(list, painter, theme, m, displayScale(), clip); !drawn)
    {
        return drawn;
    }
    bool isMissing = search.isReady() && !search.query().text.empty() && search.results().found.empty();
    Result<void> drawn = painter.drawLine(list, summary(), m, tabWidth, std::round(summaryRect.x + leftPadding * m.advance),
                                          summaryRect.y + m.baseline, summaryRect.x, summaryRect.x + summaryRect.width,
                                          isMissing ? theme.error : theme.mutedText, clip);
    if (!drawn)
    {
        return drawn;
    }
    uint16_t rowsClip = list.addClip(rowsRect.x, rowsRect.y, rowsRect.width, rowsRect.height);
    double top = scroll();
    size_t end = std::min(static_cast<size_t>(std::ceil(top + visibleRows())), search.rowCount());
    for (size_t row = static_cast<size_t>(top); row < end; ++row)
    {
        if (drawn = drawRow(list, row, rowsClip); !drawn)
        {
            return drawn;
        }
    }
    return {};
}

} // namespace osmium::editor
