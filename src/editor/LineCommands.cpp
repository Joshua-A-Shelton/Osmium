#include "editor/LineCommands.h"

#include "platform/Platform.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace osmium::editor {

namespace {

struct Action
{
    std::string_view name;
    void (*run)(TextState& state);
};

// Moving; the select commands take the selections along. The clipboard's
// commands are in runLineCommand.
constexpr Action actions[] = {
    {"edit.undo", [](TextState& s) { s.undo(); }},
    {"edit.redo", [](TextState& s) { s.redo(); }},
    {"edit.deleteLeft", [](TextState& s) { s.deleteBackward(); }},
    {"edit.deleteRight", [](TextState& s) { s.deleteForward(); }},
    {"edit.deleteWordLeft", [](TextState& s) { s.deleteWordBackward(); }},
    {"edit.deleteWordRight", [](TextState& s) { s.deleteWordForward(); }},
    {"cursor.left", [](TextState& s) { s.moveLeft(false); }},
    {"cursor.right", [](TextState& s) { s.moveRight(false); }},
    {"cursor.wordLeft", [](TextState& s) { s.moveWordLeft(false); }},
    {"cursor.wordRight", [](TextState& s) { s.moveWordRight(false); }},
    {"cursor.lineStart", [](TextState& s) { s.moveLineStart(false); }},
    {"cursor.lineEnd", [](TextState& s) { s.moveLineEnd(false); }},
    {"cursor.fileStart", [](TextState& s) { s.moveToStart(false); }},
    {"cursor.fileEnd", [](TextState& s) { s.moveToEnd(false); }},
    {"select.all", [](TextState& s) { s.selectAll(); }},
    {"select.left", [](TextState& s) { s.moveLeft(true); }},
    {"select.right", [](TextState& s) { s.moveRight(true); }},
    {"select.wordLeft", [](TextState& s) { s.moveWordLeft(true); }},
    {"select.wordRight", [](TextState& s) { s.moveWordRight(true); }},
    {"select.lineStart", [](TextState& s) { s.moveLineStart(true); }},
    {"select.lineEnd", [](TextState& s) { s.moveLineEnd(true); }},
    {"select.fileStart", [](TextState& s) { s.moveToStart(true); }},
    {"select.fileEnd", [](TextState& s) { s.moveToEnd(true); }},
};

// The last column selection that was copied. It's known by its text, as the
// clipboard doesn't say who filled it.
std::optional<size_t> copiedColumns;

// Some systems change line breaks on the way.
size_t hashWithoutReturns(std::string_view text)
{
    std::string plain(text);
    std::erase(plain, '\r');
    return std::hash<std::string>()(plain);
}

// False if there's nothing to copy, or it failed.
bool copySelection(const TextState& state, const std::function<void(const Error&)>& onError)
{
    std::string text = state.selectedText();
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
    bool isColumns = state.columnsHead() && text.contains('\n');
    copiedColumns = isColumns ? std::optional(hashWithoutReturns(text)) : std::nullopt;
    return true;
}

} // namespace

LineCommandResult runLineCommand(std::string_view name, TextState& state,
                                 const std::function<std::string(std::string)>& pasted,
                                 const std::function<void(const Error&)>& onError)
{
    if (name == "edit.copy")
    {
        copySelection(state, onError);
        return LineCommandResult::Unchanged;
    }
    if (name == "edit.cut")
    {
        if (!copySelection(state, onError))
        {
            return LineCommandResult::Unchanged;
        }
        state.deleteSelections();
        return LineCommandResult::Changed;
    }
    if (name == "edit.paste")
    {
        std::string text = platform::clipboardText();
        state.paste(pasted ? pasted(std::move(text)) : text);
        return LineCommandResult::Changed;
    }
    auto action = std::ranges::find(actions, name, &Action::name);
    if (action == std::end(actions))
    {
        return LineCommandResult::Unknown;
    }
    action->run(state);
    return LineCommandResult::Changed;
}

std::string onOneLine(std::string text)
{
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back(); // copying a whole line takes its break along
    }
    std::ranges::replace_if(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; }, ' ');
    return text;
}

bool isCopiedColumns(std::string_view text)
{
    return copiedColumns && copiedColumns == hashWithoutReturns(text);
}

bool isTypedText(std::string_view text)
{
    return !text.empty() &&
           std::ranges::none_of(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}

} // namespace osmium::editor
