// TextView's input: commands (from shortcuts), typed text and the mouse,
// turned into calls on the Buffer.

#include "editor/TextView.h"

#include "editor/LineCommands.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace osmium::editor {

bool TextView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    if (!buffer)
    {
        return false;
    }
    switch (event.type)
    {
    case EventType::TextInput:
        return handleText(event.text);
    case EventType::MouseDown:
        return handleMouseDown(event);
    case EventType::MouseMoved:
        if (dragUnit == DragUnit::None)
        {
            return false;
        }
        dragTo(offsetAt(event.x, event.y));
        changed();
        return true;
    case EventType::MouseUp:
        if (event.button == platform::MouseButton::Left)
        {
            dragUnit = DragUnit::None;
        }
        return true;
    case EventType::Wheel:
    {
        // Shift turns vertical scrolling into sideways.
        float x = event.wheelX;
        float y = event.wheelY;
        if (event.modifiers.shift && x == 0.0f)
        {
            std::swap(x, y);
        }
        scrollByWheel(x, y);
        return true;
    }
    default:
        return false;
    }
}

platform::PointerShape TextView::pointerShape(float x, float y) const
{
    return isOverText(x, y) || dragUnit != DragUnit::None ? platform::PointerShape::Text
                                                          : platform::PointerShape::Arrow;
}

void TextView::changed()
{
    revealCaret();
    if (onChanged)
    {
        onChanged();
    }
}

// The commands that need more than one line, or the view itself. The rest
// are in LineCommands.
const TextView::Action TextView::actions[] = {
    {"edit.newline", [](TextView& v) { v.buffer->newline(); }},
    {"edit.tab", [](TextView& v) { v.buffer->insertTab(); }},
    {"cursor.up", [](TextView& v) { v.buffer->moveLines(-1, false); }},
    {"cursor.down", [](TextView& v) { v.buffer->moveLines(1, false); }},
    {"cursor.pageUp", [](TextView& v) { v.buffer->moveLines(-static_cast<long>(v.pageLines()), false); }},
    {"cursor.pageDown", [](TextView& v) { v.buffer->moveLines(static_cast<long>(v.pageLines()), false); }},
    {"cursor.addAbove", [](TextView& v) { v.buffer->addCursorAbove(); }},
    {"cursor.addBelow", [](TextView& v) { v.buffer->addCursorBelow(); }},
    {"cursor.single", [](TextView& v) { v.buffer->keepPrimaryCursor(); }},
    {"select.up", [](TextView& v) { v.buffer->moveLines(-1, true); }},
    {"select.down", [](TextView& v) { v.buffer->moveLines(1, true); }},
    {"select.pageUp", [](TextView& v) { v.buffer->moveLines(-static_cast<long>(v.pageLines()), true); }},
    {"select.pageDown", [](TextView& v) { v.buffer->moveLines(static_cast<long>(v.pageLines()), true); }},

    // The view alone; the caret stays where it is.
    {"scroll.up", [](TextView& v) { v.scrollByLines(-1); }, false},
    {"scroll.down", [](TextView& v) { v.scrollByLines(1); }, false},
};

bool TextView::runCommand(std::string_view name)
{
    auto action = std::ranges::find(actions, name, &Action::name);
    if (!buffer)
    {
        return false;
    }
    if (action == std::end(actions))
    {
        LineCommandResult result = runLineCommand(name, *buffer, nullptr, onError);
        if (result == LineCommandResult::Changed)
        {
            changed();
        }
        return result != LineCommandResult::Unknown;
    }
    action->run(*this);
    if (action->changes)
    {
        changed();
    }
    return true;
}

bool TextView::handleText(const std::string& text)
{
    if (!isTypedText(text))
    {
        return false;
    }
    buffer->type(text);
    changed();
    return true;
}

// A click places the caret, Shift+click extends the selection, Alt+click
// adds a cursor; double and triple clicks select words and lines, and a
// drag goes on selecting by the same unit.
bool TextView::handleMouseDown(const platform::Event& event)
{
    if (event.button != platform::MouseButton::Left)
    {
        return false;
    }
    size_t offset = offsetAt(event.x, event.y);
    if (event.modifiers.alt)
    {
        buffer->addCursor(offset);
        dragUnit = DragUnit::None;
    }
    else if (event.clicks >= 2)
    {
        dragUnit = event.clicks == 2 ? DragUnit::Word : DragUnit::Line;
        dragOrigin = dragUnit == DragUnit::Word ? buffer->wordRangeAt(offset) : buffer->lineRangeAt(offset);
        buffer->setSelection(dragOrigin.start, dragOrigin.end);
    }
    else
    {
        buffer->setCursor(offset, event.modifiers.shift);
        dragUnit = DragUnit::Character;
    }
    changed();
    return true;
}

void TextView::dragTo(size_t offset)
{
    if (dragUnit == DragUnit::Character)
    {
        buffer->setCursor(offset, true);
        return;
    }
    TextRange here = dragUnit == DragUnit::Word ? buffer->wordRangeAt(offset) : buffer->lineRangeAt(offset);
    if (here.start < dragOrigin.start)
    {
        buffer->setSelection(dragOrigin.end, here.start);
    }
    else
    {
        buffer->setSelection(dragOrigin.start, std::max(here.end, dragOrigin.end));
    }
}

} // namespace osmium::editor
