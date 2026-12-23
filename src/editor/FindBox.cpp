#include "editor/FindBox.h"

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
constexpr size_t shortestField = 14;
constexpr size_t countWidth = 14; // "1234 of 12345"

constexpr TextFieldStyle fieldStyle(const FindBoxStyle& style)
{
    return {.fontSize = style.fontSize, .lineSpacing = style.lineSpacing};
}

} // namespace

FindBox::FindBox(TextPainter& textPainter, const Theme& colors, FindSettings& findSettings, Finder& paneFinder,
                 FindBoxStyle boxStyle)
    : painter(textPainter), theme(colors), settings(findSettings), finder(paneFinder), style(boxStyle),
      queryField(&add(std::make_unique<TextField>(textPainter, colors, "Find", fieldStyle(boxStyle)))),
      replacementField(&add(std::make_unique<TextField>(textPainter, colors, "Replace with", fieldStyle(boxStyle))))
{
    for (auto [field, which] : {std::pair(queryField, Focus::Query), std::pair(replacementField, Focus::Replacement)})
    {
        field->setOnChanged([this] { fieldChanged(); });
        field->setOnFocused([this, which] {
            focus = which;
            if (onFocused)
            {
                onFocused();
            }
        });
    }
}

void FindBox::setOnError(std::function<void(const Error&)> callback)
{
    queryField->setOnError(callback);
    replacementField->setOnError(std::move(callback));
}

TextField* FindBox::focusedField() const
{
    return !isOpen || focus == Focus::Text ? nullptr : focus == Focus::Query ? queryField : replacementField;
}

void FindBox::sync()
{
    if (queryField->text() != settings.query.text)
    {
        queryField->setText(settings.query.text);
    }
    if (replacementField->text() != settings.replacement)
    {
        replacementField->setText(settings.replacement);
    }
    if (isOpen)
    {
        requestLayout(); // the buttons show which options apply
    }
}

void FindBox::changed()
{
    requestLayout();
    if (onChanged)
    {
        onChanged();
    }
}

void FindBox::fieldChanged()
{
    settings.replacement = replacementField->text();
    if (std::string typed = queryField->text(); typed != settings.query.text)
    {
        settings.query.text = std::move(typed);
        finder.request(Finder::Step::Nearest);
    }
    changed();
}

// --- Commands ---------------------------------------------------------------------

void FindBox::open(bool withReplacement)
{
    // What's selected in the text is what to look for; or where, if it's
    // several lines.
    const TextState& text = *finder.textState();
    const Cursor& cursor = text.primaryCursor();
    if (!focusedField() && cursor.hasSelection())
    {
        const buffer::Rope& rope = text.buffer().text();
        if (rope.lineOf(cursor.start()) == rope.lineOf(cursor.end()))
        {
            // Unless that's what the pattern found: then it's still wanted.
            if (!settings.query.isRegex || !finder.current())
            {
                std::string selected = rope.text(cursor.start(), cursor.end());
                settings.query.text = settings.query.isRegex ? regexEscaped(selected) : selected;
                queryField->setText(settings.query.text);
            }
        }
        else
        {
            finder.setLimit(TextRange{cursor.start(), cursor.end()});
        }
    }
    isOpen = true;
    replaces = replaces || withReplacement;
    finder.setShown(true);
    setFocus(Focus::Query);
}

void FindBox::close()
{
    isOpen = false;
    focus = Focus::Text;
    finder.setShown(false);
    changed();
}

void FindBox::setFocus(Focus where)
{
    focus = where;
    TextField& field = *focusedField();
    field.select(0, field.text().size());
    changed(); // which gives it the keyboard
}

void FindBox::toggle(bool& option)
{
    option = !option;
    finder.request(Finder::Step::Nearest);
    changed();
}

void FindBox::toggleLimit()
{
    const Cursor& cursor = finder.textState()->primaryCursor();
    finder.setLimit(finder.limit() || !cursor.hasSelection() ? std::nullopt
                                                             : std::optional(TextRange{cursor.start(), cursor.end()}));
    changed();
}

bool FindBox::runCommand(std::string_view name)
{
    if (!name.starts_with("find.") || !finder.textState())
    {
        return false;
    }
    if (name == "find.show" || name == "find.showReplace")
    {
        open(name == "find.showReplace");
        return true;
    }
    if (name == "find.close")
    {
        close();
        return true;
    }
    if (name == "find.next" || name == "find.previous")
    {
        if (settings.query.text.empty())
        {
            open(false);
            return true;
        }
        finder.request(name == "find.next" ? Finder::Step::Next : Finder::Step::Previous);
        return true;
    }
    // The others are about what's in the box, so it should be seen.
    bool isAboutReplacing = name == "find.replace" || name == "find.replaceAll";
    if (!isOpen || (isAboutReplacing && !replaces))
    {
        open(isAboutReplacing);
        return true;
    }
    if (name == "find.replace" || name == "find.replaceAll")
    {
        finder.request(name == "find.replace" ? Finder::Step::Replace : Finder::Step::ReplaceAll);
    }
    else if (name == "find.matchCase")
    {
        toggle(settings.query.matchCase);
    }
    else if (name == "find.wholeWords")
    {
        toggle(settings.query.wholeWords);
    }
    else if (name == "find.regex")
    {
        toggle(settings.query.isRegex);
    }
    else if (name == "find.inSelection")
    {
        toggleLimit();
    }
    else if (name == "find.toggleReplace")
    {
        replaces = !replaces;
        setFocus(replaces ? Focus::Replacement : Focus::Query);
    }
    else if (name == "find.otherField")
    {
        setFocus(focus == Focus::Query && replaces ? Focus::Replacement : Focus::Query);
    }
    else
    {
        return false;
    }
    return true;
}

std::string_view FindBox::keyContext() const
{
    return focus == Focus::Replacement ? replaceContext : findContext;
}

// --- Layout -----------------------------------------------------------------------

LineMetrics FindBox::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

void FindBox::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

ui::Size FindBox::naturalSize() const
{
    if (!isOpen)
    {
        return {};
    }
    float row = metrics().lineHeight;
    float padding = std::round(style.padding * displayScale());
    return {0, replaces ? 2.0f * row + 3.0f * padding : row + 2.0f * padding};
}

void FindBox::layout()
{
    buttons.clear();
    countRect = {};
    if (!isOpen)
    {
        place(*queryField, {});
        place(*replacementField, {});
        return;
    }
    LineMetrics m = metrics();
    float padding = std::round(style.padding * displayScale());
    float gap = std::round(style.gap * displayScale());
    float right = bounds().x + bounds().width - padding;
    float top = bounds().y + padding;
    float secondTop = top + m.lineHeight + padding;
    auto widthOf = [&](std::string_view label) { return TextButtons::widthOf(label, painter, m); };

    float left = bounds().x + padding;
    std::string_view fold = replaces ? "▾" : "▸";
    buttons.add("find.toggleReplace", fold, {left, top, widthOf(fold), m.lineHeight});
    left += widthOf(fold) + gap;

    // From the right end, as far as there's room beside the field: what
    // matters most comes first.
    struct Part
    {
        std::string_view command; // none: the number of matches
        std::string_view label;
        bool isOn;
        float width;
        int order; // from left to right
    };
    std::vector<Part> parts = {
        {"find.close", "×", false, widthOf("×"), 7},
        {"", "", false, static_cast<float>(countWidth) * m.advance, 4},
        {"find.next", "↓", false, widthOf("↓"), 6},
        {"find.previous", "↑", false, widthOf("↑"), 5},
        {"find.matchCase", "Aa", settings.query.matchCase, widthOf("Aa"), 0},
        {"find.wholeWords", "Word", settings.query.wholeWords, widthOf("Word"), 1},
        {"find.regex", ".*", settings.query.isRegex, widthOf(".*"), 2},
        {"find.inSelection", "Selection", finder.limit().has_value(), widthOf("Selection"), 3},
    };
    float room = right - left - static_cast<float>(shortestField) * m.advance;
    size_t fitting = 0;
    float used = 0;
    while (fitting < parts.size() && used + parts[fitting].width + gap <= room)
    {
        used += parts[fitting].width + gap;
        ++fitting;
    }
    parts.resize(fitting);
    std::ranges::sort(parts, {}, &Part::order);
    float fieldWidth = std::max(0.0f, std::round(right - used - left));
    float x = left + fieldWidth + gap;
    for (const Part& part : parts)
    {
        ui::Rect partRect = {x, top, part.width, m.lineHeight};
        if (part.command.empty())
        {
            countRect = partRect;
        }
        else
        {
            buttons.add(part.command, part.label, partRect, part.isOn);
        }
        x += part.width + gap;
    }
    place(*queryField, {left, top, fieldWidth, m.lineHeight});

    if (!replaces)
    {
        place(*replacementField, {});
        return;
    }
    // The second field is as wide as the first, unless its buttons need more.
    float buttonsWidth = widthOf("Replace") + widthOf("Replace All") + 2.0f * gap;
    fieldWidth = std::clamp(right - left - buttonsWidth, 0.0f, fieldWidth);
    place(*replacementField, {left, secondTop, fieldWidth, m.lineHeight});
    x = left + fieldWidth + gap;
    buttons.add("find.replace", "Replace", {x, secondTop, widthOf("Replace"), m.lineHeight});
    x += widthOf("Replace") + gap;
    buttons.add("find.replaceAll", "Replace All", {x, secondTop, widthOf("Replace All"), m.lineHeight});
}

// --- Input ------------------------------------------------------------------------

void FindBox::pointerLeft()
{
    if (buttons.pointerLeft())
    {
        requestRedraw();
    }
}

bool FindBox::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    switch (event.type)
    {
    case EventType::MouseDown:
        buttons.press(event);
        return true;
    case EventType::MouseUp:
        if (std::string_view command = buttons.release(event); !command.empty())
        {
            runCommand(command);
        }
        return true;
    case EventType::MouseMoved:
        if (buttons.pointerAt(event.x, event.y))
        {
            requestRedraw();
        }
        return true;
    default:
        return false;
    }
}

// --- Drawing ----------------------------------------------------------------------

std::string FindBox::problem() const
{
    return isOpen ? check.problem(settings.query) : "";
}

std::string FindBox::countText() const
{
    if (!problem().empty())
    {
        return "Not valid"; // the status line says why
    }
    size_t count = finder.matches().size();
    if (settings.query.text.empty() || (count == 0 && !finder.isReady()))
    {
        return "";
    }
    if (count == 0)
    {
        return "Not found";
    }
    std::string_view more = finder.isCut() ? "+" : "";
    std::optional<size_t> current = finder.current();
    return current ? std::format("{} of {}{}", *current + 1, count, more) : std::format("{}{} found", count, more);
}

Result<void> FindBox::draw(render::DrawList& list)
{
    const ui::Rect& area = bounds();
    if (!isOpen || area.height <= 0)
    {
        return {};
    }
    float line = std::max(1.0f, std::round(displayScale()));
    list.addRect(area.x, area.y, area.width, area.height, theme.popup);
    list.addRect(area.x, area.y + area.height - line, area.width, line, theme.border);
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    LineMetrics m = metrics();
    if (Result<void> drawn = buttons.draw(list, painter, theme, m, displayScale(), clip); !drawn)
    {
        return drawn;
    }
    std::string count = countText(); // in the middle of its place
    float width = painter.width(count, m);
    return painter.drawLine(list, count, m, tabWidth, std::round(countRect.x + (countRect.width - width) / 2.0f),
                            countRect.y + m.baseline, countRect.x, countRect.x + countRect.width,
                            finder.matches().empty() ? theme.error : theme.mutedText, clip);
}

} // namespace osmium::editor
