#include "editor/TextField.h"

#include "editor/LineCommands.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace osmium::editor {

namespace {

constexpr float padding = 1.0f; // columns, on both sides

// Pasted text on one line: line breaks and tabs become spaces.
std::string onOneLine(std::string text)
{
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back(); // copying a whole line takes its break along
    }
    std::ranges::replace_if(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; }, ' ');
    return text;
}

} // namespace

TextField::TextField(TextPainter& textPainter, const Theme& colors, std::string hintText, TextFieldStyle fieldStyle,
                     std::string_view text)
    : painter(textPainter)
    , theme(colors)
    , style(fieldStyle)
    , hint(std::move(hintText))
    , buffer(Document{.path = {}, .text = buffer::Rope(text), .stamp = {}, .realPath = {}})
    , state(buffer)
{
}

void TextField::setText(std::string_view text)
{
    state.selectAll();
    state.paste(text);
    revealCaret();
    requestRedraw();
}

void TextField::focusGained()
{
    if (onFocused)
    {
        onFocused();
    }
}

void TextField::setCaretVisible(bool visible)
{
    if (visible != caretVisible)
    {
        caretVisible = visible;
        requestRedraw();
    }
}

LineMetrics TextField::metrics() const
{
    return painter.metrics(style.fontSize * displayScale(), style.lineSpacing);
}

void TextField::displayScaleChanged()
{
    painter.preloadAscii(metrics().pixelSize);
}

ui::Size TextField::naturalSize() const
{
    return {0, metrics().lineHeight};
}

void TextField::layout()
{
    revealCaret();
}

float TextField::textLeft() const
{
    return bounds().x + std::round(padding * metrics().advance);
}

float TextField::visibleColumns() const
{
    return std::max(1.0f, bounds().width / metrics().advance - 2.0f * padding);
}

float TextField::columnX(size_t offset) const
{
    double column = static_cast<double>(buffer.columnOf(offset)) - leftColumn;
    return textLeft() + static_cast<float>(column * metrics().advance);
}

size_t TextField::offsetAt(float x) const
{
    double column = (x - textLeft()) / metrics().advance + leftColumn;
    return buffer.offsetAtColumn(0, std::max(0.0, column));
}

ui::Rect TextField::caretRect() const
{
    // As tall as a line of text, in the middle of the field.
    LineMetrics m = metrics();
    float height = std::min(bounds().height, std::round(m.pixelSize * 1.4f));
    return {std::round(columnX(state.primaryCursor().head)), std::round(bounds().y + (bounds().height - height) / 2.0f),
            std::max(1.0f, std::round(style.caretWidth * displayScale())), height};
}

void TextField::revealCaret()
{
    double caret = static_cast<double>(buffer.columnOf(state.primaryCursor().head));
    double end = static_cast<double>(buffer.columnOf(buffer.text().size()));
    double visible = visibleColumns();
    leftColumn = std::clamp(leftColumn, std::max(0.0, caret - visible), caret);
    leftColumn = std::min(leftColumn, std::max(0.0, end - visible)); // no empty room after deleting
}

void TextField::changed()
{
    revealCaret();
    requestRedraw();
    if (onChanged)
    {
        onChanged();
    }
}

bool TextField::runCommand(std::string_view name)
{
    LineCommandResult result = runLineCommand(name, state, onOneLine, onError);
    if (result == LineCommandResult::Changed)
    {
        changed();
    }
    return result != LineCommandResult::Unknown;
}

bool TextField::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    switch (event.type)
    {
    case EventType::TextInput:
        if (!isTypedText(event.text))
        {
            return false;
        }
        state.type(event.text);
        changed();
        return true;
    case EventType::MouseDown:
    {
        if (event.button != platform::MouseButton::Left)
        {
            return false;
        }
        size_t offset = offsetAt(event.x);
        dragging = event.clicks < 2;
        if (event.clicks >= 3)
        {
            state.selectAll();
        }
        else if (event.clicks == 2)
        {
            TextRange word = buffer.wordRangeAt(offset);
            state.setSelection(word.start, word.end);
        }
        else
        {
            state.setCursor(offset, event.modifiers.shift);
        }
        changed();
        return true;
    }
    case EventType::MouseMoved:
        if (dragging)
        {
            state.setCursor(offsetAt(event.x), true);
            changed();
        }
        return true;
    case EventType::MouseUp:
        dragging = false;
        return true;
    default:
        return false;
    }
}

Result<void> TextField::draw(render::DrawList& list)
{
    LineMetrics m = metrics();
    const ui::Rect& area = bounds();
    float right = area.x + area.width;
    list.addRect(area.x, area.y, area.width, area.height, theme.panel,
                 static_cast<uint8_t>(std::round(3.0f * displayScale())));
    uint16_t clip = list.addClip(area.x, area.y, area.width, area.height);
    ui::Rect caret = caretRect();

    const Cursor& cursor = state.primaryCursor();
    if (cursor.hasSelection() && hasFocus())
    {
        float from = columnX(cursor.start());
        list.addRect(from, caret.y, columnX(cursor.end()) - from, caret.height, theme.selection, 0, clip);
    }
    std::string content = text();
    bool empty = content.empty();
    double x = textLeft() - (empty ? 0.0 : leftColumn * m.advance);
    if (Result<void> drawn = painter.drawLine(list, empty ? hint : content, m, buffer.tabWidth(), x,
                                              area.y + m.baseline, area.x, right, empty ? theme.faintText : theme.text, clip);
        !drawn)
    {
        return drawn;
    }
    if (caretVisible && hasFocus())
    {
        list.addRect(caret.x, caret.y, caret.width, caret.height, theme.caret, 0, clip);
    }
    return {};
}

} // namespace osmium::editor
