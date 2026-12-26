#pragma once

// The editing commands that make sense within one line: undo, the
// clipboard, deleting, moving and selecting. A file's text (TextView) and
// one-line fields (TextField) share them.

#include "core/Error.h"
#include "editor/TextState.h"

#include <functional>
#include <string>
#include <string_view>

namespace osmium::editor {

enum class LineCommandResult
{
    Unknown,   // not one of these
    Unchanged, // done, and the text and cursors are as they were (copying)
    Changed,
};

// Carries out a command on a text. `pasted` prepares text from the
// clipboard (null: as it is); `onError` is told if the clipboard fails.
LineCommandResult runLineCommand(std::string_view name, TextState& state,
                                 const std::function<std::string(std::string)>& pasted,
                                 const std::function<void(const Error&)>& onError);

// For `pasted`: the text on one line, with spaces for line breaks and tabs.
std::string onOneLine(std::string text);

// Whether this text, from the clipboard, was a column selection, and was
// copied by runLineCommand.
bool isCopiedColumns(std::string_view text);

// Whether a TextInput event's text is to be typed: control characters
// aren't (Enter, Tab and Backspace are shortcuts).
bool isTypedText(std::string_view text);

} // namespace osmium::editor
