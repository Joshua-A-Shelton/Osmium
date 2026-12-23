#pragma once

// Editing that knows the language (spec §8.5): closing pairs, indenting by
// brackets, moving pasted lines to their level, and comments. Brackets in
// strings and comments don't count.
//
// Each is for every cursor of a file's text. Without a language, they do
// what the TextState does by itself.

#include "editor/Highlighter.h"
#include "editor/TextState.h"

#include <string_view>

namespace osmium::editor {

// What was typed. A closing bracket that comes first in its line goes to the
// level of its opening one. With `closePairs`, an opening bracket or a quote
// also gets its closing one, if nothing follows that it would be in the way of;
// typing that steps over it; and what's selected is put between the two.
void typeText(TextState& state, Highlighter& highlighter, std::string_view text, bool closePairs);
// Backspace. Between an empty pair it takes both.
void deleteLeft(TextState& state, Highlighter& highlighter, bool closePairs);
// Enter: one level deeper after an opening bracket. If the closing one is next
// to it, that gets a line of its own.
void breakLine(TextState& state, Highlighter& highlighter);
// Pastes, and then moves the lines to the level they're at now. That's an edit
// of its own: one undo leaves them as they were copied.
void pasteText(TextState& state, Highlighter& highlighter, std::string_view text);

// Tab: indents the lines if a selection goes over several, else it types one.
void indent(TextState& state);
void outdent(TextState& state); // the cursors' lines
// Makes the cursors' lines comments, or if they all are, text again.
void toggleComment(TextState& state, Highlighter& highlighter);

} // namespace osmium::editor
