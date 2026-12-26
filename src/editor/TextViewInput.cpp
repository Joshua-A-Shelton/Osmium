// TextView's input: commands (from shortcuts), typed text and the mouse,
// turned into calls on the TextState.

#include "editor/TextView.h"

#include "editor/LineCommands.h"
#include "editor/Typing.h"
#include "platform/Platform.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace osmium::editor {

bool TextView::handleEvent(const platform::Event& event)
{
    using platform::EventType;
    if (!state)
    {
        return false;
    }
    if (handleCompletionMouse(event) || handleRenameMouse(event))
    {
        return true;
    }
    switch (event.type)
    {
    case EventType::TextInput:
        return handleText(event.text);
    case EventType::MouseDown:
        return handleMouseDown(event);
    case EventType::MouseMoved:
        pointerMoved(event.x, event.y);
        isRenaming() ? removeLink() : updateLink(event);
        setOverviewHover(dragUnit == DragUnit::None ? overviewAt(event.x) : std::nullopt);
        if (overviewDrag)
        {
            dragOverview(event.y);
            return true;
        }
        if (dragUnit == DragUnit::None)
        {
            return false;
        }
        if (dragUnit != DragUnit::Columns)
        {
            dragTo(offsetAt(event.x, event.y));
            changed();
        }
        else if (LineColumn place = placeAt(event.x, event.y); dragMoved || place != dragCorner)
        {
            dragMoved = true;
            state->selectColumns(dragCorner, place);
            changed();
        }
        return true;
    case EventType::MouseUp:
        if (overviewDrag && event.button == platform::MouseButton::Left)
        {
            overviewDrag.reset();
            requestRedraw();
            return true;
        }
        if (event.button == dragButton)
        {
            dragUnit = DragUnit::None;
        }
        return true;
    case EventType::Wheel:
    {
        if (event.modifiers.ctrl && !event.modifiers.shift && !event.modifiers.alt && onZoom)
        {
            if (isRenaming())
            {
                rename->cancel(); // as for every other command
            }
            onZoom(event.wheelY);
            return true;
        }
        // Shift turns vertical scrolling into sideways.
        float x = event.wheelX;
        float y = event.wheelY;
        if (event.modifiers.shift && x == 0.0f)
        {
            std::swap(x, y);
        }
        hideMessage();
        cancelAbout();
        scrollByWheel(x, y);
        return true;
    }
    default:
        return false;
    }
}

platform::PointerShape TextView::pointerShape(float x, float y) const
{
    if (link && link->leadsSomewhere)
    {
        return platform::PointerShape::Hand;
    }
    if (completionBox.contains(x, y) || documentationBox.contains(x, y) || (isRenaming() && renameBox.contains(x, y)))
    {
        return platform::PointerShape::Arrow;
    }
    return isOverText(x, y) || dragUnit != DragUnit::None ? platform::PointerShape::Text
                                                          : platform::PointerShape::Arrow;
}

void TextView::pointerLeft()
{
    setOverviewHover(std::nullopt);
    if (renameButtons.pointerLeft())
    {
        requestRedraw();
    }
    removeLink();
    if (askedAbout && askedAbout->byPointer)
    {
        cancelAbout();
    }
    if (shownMessage && shownMessage->byPointer)
    {
        hideMessage();
    }
}

void TextView::focusGained()
{
    if (completion)
    {
        completion->close(); // it was left open
    }
    if (onFocused)
    {
        onFocused();
    }
}

void TextView::changed()
{
    hideMessage();
    cancelAbout();
    if (completion)
    {
        completion->update();
    }
    revealCaret();
    if (onChanged)
    {
        onChanged();
    }
}

// The commands that need more than one line, the language, or the view
// itself. The rest are in LineCommands.
const TextView::Action TextView::actions[] = {
    {"edit.newline", [](TextView& v) { breakLine(*v.state, *v.highlighter); }},
    {"edit.deleteLeft", [](TextView& v) { deleteLeft(*v.state, *v.highlighter, v.style.closePairs); }},
    {"edit.paste",
     [](TextView& v) {
         std::string text = platform::clipboardText();
         isCopiedColumns(text) ? v.state->pasteColumns(text) : pasteText(*v.state, *v.highlighter, text);
     }},
    {"edit.tab", [](TextView& v) { indent(*v.state); }},
    {"edit.outdent", [](TextView& v) { outdent(*v.state); }},
    {"edit.comment", [](TextView& v) { toggleComment(*v.state, *v.highlighter); }},
    {"cursor.bracket", [](TextView& v) { v.brackets ? v.brackets->goToPartner() : void(); }},
    {"cursor.up", [](TextView& v) { v.state->moveLines(-1, false); }},
    {"cursor.down", [](TextView& v) { v.state->moveLines(1, false); }},
    {"cursor.pageUp", [](TextView& v) { v.state->moveLines(-static_cast<long>(v.pageLines()), false); }},
    {"cursor.pageDown", [](TextView& v) { v.state->moveLines(static_cast<long>(v.pageLines()), false); }},
    {"cursor.addAbove", [](TextView& v) { v.state->addCursorAbove(); }},
    {"cursor.addBelow", [](TextView& v) { v.state->addCursorBelow(); }},
    {"cursor.single", [](TextView& v) { v.state->keepPrimaryCursor(); }},
    {"select.up", [](TextView& v) { v.state->moveLines(-1, true); }},
    {"select.down", [](TextView& v) { v.state->moveLines(1, true); }},
    {"select.pageUp", [](TextView& v) { v.state->moveLines(-static_cast<long>(v.pageLines()), true); }},
    {"select.pageDown", [](TextView& v) { v.state->moveLines(static_cast<long>(v.pageLines()), true); }},
    {"select.columnsLeft", [](TextView& v) { v.state->growColumns(0, -1); }},
    {"select.columnsRight", [](TextView& v) { v.state->growColumns(0, 1); }},
    {"select.columnsUp", [](TextView& v) { v.state->growColumns(-1, 0); }},
    {"select.columnsDown", [](TextView& v) { v.state->growColumns(1, 0); }},
    {"select.columnsPageUp", [](TextView& v) { v.state->growColumns(-static_cast<long>(v.pageLines()), 0); }},
    {"select.columnsPageDown", [](TextView& v) { v.state->growColumns(static_cast<long>(v.pageLines()), 0); }},

    // The view alone; the caret stays where it is.
    {"scroll.up", [](TextView& v) { v.scrollByLines(-1); }, false},
    {"scroll.down", [](TextView& v) { v.scrollByLines(1); }, false},

    {"code.documentation", [](TextView& v) { v.askAbout(v.state->primaryCursor().head, false); }, false},
    {"code.rename",
     [](TextView& v) {
         v.hideMessage();
         v.cancelAbout();
         v.completion ? v.completion->close() : void();
         v.onRename ? v.onRename() : void();
     },
     false},
    {"code.suggestions",
     [](TextView& v) {
         v.hideMessage();
         v.completion && !v.refusesEdit() ? v.completion->request() : void();
     },
     false},
};

bool TextView::runCommand(std::string_view name)
{
    auto action = std::ranges::find(actions, name, &Action::name);
    if (!state)
    {
        return false;
    }
    if (runCompletionCommand(name) || runRenameCommand(name))
    {
        return true;
    }
    if (name == "cursor.single")
    {
        hideMessage(); // Escape, that is
        cancelAbout();
    }
    if (name.starts_with("edit.") && name != "edit.copy" && refusesEdit())
    {
        return true;
    }
    if (action == std::end(actions))
    {
        LineCommandResult result = runLineCommand(name, *state, nullptr, onError);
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
    if (isRenaming())
    {
        rename->name().type(text);
        nameEdited();
        return true;
    }
    if (refusesEdit())
    {
        return true;
    }
    typeText(*state, *highlighter, text, style.closePairs);
    if (completion)
    {
        completion->typed();
    }
    changed();
    return true;
}

// A click places the caret, Shift+click extends the selection, Alt+click
// adds a cursor; double and triple clicks select words and lines, and a
// drag goes on selecting by the same unit. A drag with Alt, or with the middle
// button, selects columns.
bool TextView::handleMouseDown(const platform::Event& event)
{
    if (std::optional<OverviewPart> part = overviewAt(event.x))
    {
        if (event.button == platform::MouseButton::Left)
        {
            grabOverview(*part, event.y);
        }
        return true;
    }
    if (event.button == platform::MouseButton::Middle)
    {
        if (dragUnit == DragUnit::None)
        {
            dragUnit = DragUnit::Columns;
            dragButton = event.button;
            dragCorner = placeAt(event.x, event.y);
            dragMoved = false;
        }
        return true;
    }
    if (event.button != platform::MouseButton::Left)
    {
        return false;
    }
    dragButton = event.button;
    size_t offset = offsetAt(event.x, event.y);
    bool isLink = event.modifiers.ctrl && !event.modifiers.alt && !event.modifiers.shift;
    if (std::optional<size_t> clicked = isLink ? nameAt(event.x, event.y) : std::nullopt)
    {
        state->jump = Jump::IfFar;
        state->setCursor(*clicked, false);
        removeLink();
        changed();
        if (onGoToDefinition)
        {
            onGoToDefinition();
        }
        return true;
    }
    if (event.modifiers.alt)
    {
        state->addCursor(offset);
        dragUnit = DragUnit::Columns;
        dragCorner = placeAt(event.x, event.y);
        dragMoved = false;
    }
    else if (event.clicks >= 2)
    {
        dragUnit = event.clicks == 2 ? DragUnit::Word : DragUnit::Line;
        dragOrigin = unitAt(offset);
        state->setSelection(dragOrigin.start, dragOrigin.end);
    }
    else
    {
        state->jump = event.modifiers.shift ? Jump::No : Jump::IfFar;
        state->setCursor(offset, event.modifiers.shift);
        dragUnit = DragUnit::Character;
    }
    changed();
    return true;
}

TextRange TextView::unitAt(size_t offset) const
{
    const Buffer& buffer = state->buffer();
    return dragUnit == DragUnit::Word ? buffer.wordRangeAt(offset) : buffer.lineRangeAt(offset);
}

void TextView::dragTo(size_t offset)
{
    if (dragUnit == DragUnit::Character)
    {
        state->setCursor(offset, true);
        return;
    }
    TextRange here = unitAt(offset);
    if (here.start < dragOrigin.start)
    {
        state->setSelection(dragOrigin.end, here.start);
    }
    else
    {
        state->setSelection(dragOrigin.start, std::max(here.end, dragOrigin.end));
    }
}

} // namespace osmium::editor
