#pragma once

// The editing commands that make sense within one line: undo, the
// clipboard, deleting, moving and selecting. A file's text (TextView) and
// one-line fields (TextField) share them.

#include "core/Error.h"
#include "editor/Buffer.h"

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

// Carries out a command on a buffer. `pasted` prepares text from the
// clipboard (null: as it is); `onError` is told if the clipboard fails.
LineCommandResult runLineCommand(std::string_view name, Buffer& buffer,
                                 const std::function<std::string(std::string)>& pasted,
                                 const std::function<void(const Error&)>& onError);

// Whether a TextInput event's text is to be typed: control characters
// aren't (Enter, Tab and Backspace are shortcuts).
bool isTypedText(std::string_view text);

} // namespace osmium::editor
