#include "editor/LineCommands.h"

#include "platform/Platform.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace osmium::editor {

namespace {

struct Action
{
    std::string_view name;
    void (*run)(Buffer& buffer);
};

// Moving; the select commands take the selections along. The clipboard's
// commands are in runLineCommand.
constexpr Action actions[] = {
    {"edit.undo", [](Buffer& b) { b.undo(); }},
    {"edit.redo", [](Buffer& b) { b.redo(); }},
    {"edit.deleteLeft", [](Buffer& b) { b.deleteBackward(); }},
    {"edit.deleteRight", [](Buffer& b) { b.deleteForward(); }},
    {"edit.deleteWordLeft", [](Buffer& b) { b.deleteWordBackward(); }},
    {"edit.deleteWordRight", [](Buffer& b) { b.deleteWordForward(); }},
    {"cursor.left", [](Buffer& b) { b.moveLeft(false); }},
    {"cursor.right", [](Buffer& b) { b.moveRight(false); }},
    {"cursor.wordLeft", [](Buffer& b) { b.moveWordLeft(false); }},
    {"cursor.wordRight", [](Buffer& b) { b.moveWordRight(false); }},
    {"cursor.lineStart", [](Buffer& b) { b.moveLineStart(false); }},
    {"cursor.lineEnd", [](Buffer& b) { b.moveLineEnd(false); }},
    {"cursor.fileStart", [](Buffer& b) { b.moveToStart(false); }},
    {"cursor.fileEnd", [](Buffer& b) { b.moveToEnd(false); }},
    {"select.all", [](Buffer& b) { b.selectAll(); }},
    {"select.left", [](Buffer& b) { b.moveLeft(true); }},
    {"select.right", [](Buffer& b) { b.moveRight(true); }},
    {"select.wordLeft", [](Buffer& b) { b.moveWordLeft(true); }},
    {"select.wordRight", [](Buffer& b) { b.moveWordRight(true); }},
    {"select.lineStart", [](Buffer& b) { b.moveLineStart(true); }},
    {"select.lineEnd", [](Buffer& b) { b.moveLineEnd(true); }},
    {"select.fileStart", [](Buffer& b) { b.moveToStart(true); }},
    {"select.fileEnd", [](Buffer& b) { b.moveToEnd(true); }},
};

// False if there's nothing to copy, or it failed.
bool copySelection(const Buffer& buffer, const std::function<void(const Error&)>& onError)
{
    std::string text = buffer.selectedText();
    if (text.empty())
    {
        return false;
    }
    if (Result<void> copied = platform::setClipboardText(text); !copied)
    {
        if (onError)
        {
            onError(copied.error());
        }
        return false;
    }
    return true;
}

} // namespace

LineCommandResult runLineCommand(std::string_view name, Buffer& buffer,
                                 const std::function<std::string(std::string)>& pasted,
                                 const std::function<void(const Error&)>& onError)
{
    if (name == "edit.copy")
    {
        copySelection(buffer, onError);
        return LineCommandResult::Unchanged;
    }
    if (name == "edit.cut")
    {
        if (!copySelection(buffer, onError))
        {
            return LineCommandResult::Unchanged;
        }
        buffer.deleteSelections();
        return LineCommandResult::Changed;
    }
    if (name == "edit.paste")
    {
        std::string text = platform::clipboardText();
        buffer.paste(pasted ? pasted(std::move(text)) : text);
        return LineCommandResult::Changed;
    }
    auto action = std::ranges::find(actions, name, &Action::name);
    if (action == std::end(actions))
    {
        return LineCommandResult::Unknown;
    }
    action->run(buffer);
    return LineCommandResult::Changed;
}

bool isTypedText(std::string_view text)
{
    return !text.empty() &&
           std::ranges::none_of(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}

} // namespace osmium::editor
