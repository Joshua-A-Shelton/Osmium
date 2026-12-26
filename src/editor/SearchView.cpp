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

constexpr std::string_view noFolder = "Ctrl+K Ctrl+O to open a folder";

} // namespace

SearchView::SearchView(TextPainter& textPainter, const Theme& colors, FolderSearch& folderSearch,
                       FolderReplace& folderReplace, Host viewHost, SearchViewStyle viewStyle)
    : painter(textPainter), theme(colors), search(folderSearch), replace(folderReplace), host(std::move(viewHost)),
      style(viewStyle),
      rows(painter, theme, search, {.openSelected = host.openSelected, .redraw = [this] { requestRedraw(); }},
           {.fontSize = style.fontSize, .lineSpacing = style.lineSpacing})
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
    rows.pointerLeft(); // another row may be under the pointer now
    requestLayout();
}

void SearchView::setQuery(const buffer::SearchQuery& query)
{
    if (query != search.query())
    {
        rows.scrollToTop();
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
        if (name == "results.up" && search.rowCount() > 0 && search.selected() == 0)
        {
            setFocus(replaces ? Focus::Replacement : Focus::Query);
            return true;
        }
        return rows.runCommand(name);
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
            rows.revealSelected();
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
            rows.revealSelected();
            host.openSelected();
        }
    }
    else
    {
        return false;
    }
    return true;
}

// --- Layout -----------------------------------------------------------------------

LineMetrics SearchView::fieldMetrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.fieldSpacing);
}

void SearchView::displayScaleChanged()
{
    painter.preloadAscii(fieldMetrics().pixelSize);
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
    rows.place({area.x, y, area.width, std::max(0.0f, area.y + area.height - y)}, displayScale());
}

// --- Input ------------------------------------------------------------------------

void SearchView::pointerLeft()
{
    rows.pointerLeft();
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
        rows.press(event);
        return true;
    case EventType::MouseUp:
        if (std::string_view command = buttons.release(event); !command.empty())
        {
            runCommand(command);
        }
        // The press gave the rows the keyboard. They only keep it if it was
        // on them.
        if (focus == Focus::Rows && !rows.bounds().contains(event.x, event.y))
        {
            setFocus(Focus::Query);
        }
        return true;
    case EventType::MouseMoved:
        rows.pointerAt(event.x, event.y);
        if (buttons.pointerAt(event.x, event.y))
        {
            requestRedraw();
        }
        return true;
    case EventType::Wheel:
        rows.wheel(event);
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
    return rows.draw(list, hasFocus());
}

} // namespace osmium::editor
