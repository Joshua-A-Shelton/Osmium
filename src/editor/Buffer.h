#pragma once

// An open file being edited (spec §7, §13 M2): its text, its cursors and
// selections, its undo history, and whether it matches what was last saved.
//
// GPU-free and window-free, so all of it is unit tested: the view draws a
// Buffer, and key and mouse handling call its commands.
//
// Offsets are byte offsets into the UTF-8 text, and always lie on a
// character boundary: never inside a UTF-8 sequence, and never between the
// '\r' and '\n' of a CRLF (which the cursor treats as one character).

#include "buffer/Rope.h"
#include "editor/Document.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

// One cursor: a caret, and the other end of its selection.
struct Cursor
{
    size_t head = 0;   // the caret: where typing goes
    size_t anchor = 0; // the selection's other end; equal to head when nothing is selected
    // The column to aim for when moving up and down, so the caret keeps its
    // column across shorter lines. Cleared by any other move.
    std::optional<size_t> goalColumn;

    size_t start() const
    {
        return head < anchor ? head : anchor;
    }
    size_t end() const
    {
        return head < anchor ? anchor : head;
    }
    bool hasSelection() const
    {
        return head != anchor;
    }
    bool operator==(const Cursor&) const = default;
};

// A range of bytes, [start, end).
struct TextRange
{
    size_t start = 0;
    size_t end = 0;
};

class Buffer
{
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // `clock` is for tests (undo groups depend on pauses in typing).
    explicit Buffer(Document document, size_t tabWidth = 4, Clock clock = std::chrono::steady_clock::now);

    // --- Contents ---
    const buffer::Rope& text() const
    {
        return rope;
    }
    const std::filesystem::path& path() const
    {
        return filePath;
    }
    LineEnding lineEnding() const
    {
        return ending;
    }
    size_t tabWidth() const
    {
        return tabs;
    }
    // Measures every line again, so it takes a moment for a huge file.
    void setTabWidth(size_t columns);
    // The widest line seen, in columns: how far the view may scroll
    // sideways. Measured at load, then grown by edits (it doesn't shrink
    // until the file is opened again).
    size_t widestLine() const
    {
        return widest;
    }

    // Where `line`'s text ends, before its line break ("\n" or "\r\n").
    size_t lineContentEnd(size_t line) const;
    // The column `offset` is at in its line (tabs expanded).
    size_t columnOf(size_t offset) const;
    // The character boundary in `line` nearest to `column` (which may be
    // fractional, for a click), at most the line's content end.
    size_t offsetAtColumn(size_t line, double column) const;
    // The boundary after / before `offset` (a CRLF counts as one character;
    // an invalid byte as one).
    size_t nextBoundary(size_t offset) const;
    size_t previousBoundary(size_t offset) const;
    // The word, run of spaces or run of punctuation at `offset`; and the
    // whole line, with its line break. For double and triple clicks.
    TextRange wordRangeAt(size_t offset) const;
    TextRange lineRangeAt(size_t offset) const;

    // --- Cursors ---
    // Sorted by position, never overlapping, and at least one.
    std::span<const Cursor> cursors() const
    {
        return cursorList;
    }
    // The cursor the view keeps in sight: the one most recently placed.
    const Cursor& primaryCursor() const
    {
        return cursorList[primary];
    }

    // Moves every cursor. With `extend` (Shift), each selection's anchor
    // stays and the selection grows or shrinks; without, selections end.
    void moveLeft(bool extend);  // a selection without extend: to its start
    void moveRight(bool extend); // ... to its end
    void moveWordLeft(bool extend);
    void moveWordRight(bool extend);
    void moveLines(long lines, bool extend); // up (negative) or down, keeping the goal column
    void moveLineStart(bool extend); // to the first non-blank, or the line's start if already there
    void moveLineEnd(bool extend);
    void moveToStart(bool extend);
    void moveToEnd(bool extend);
    void selectAll();

    // One cursor at `offset` (a click); with `extend`, the primary
    // cursor's selection reaches to it instead (a Shift+click or a drag).
    void setCursor(size_t offset, bool extend);
    // One cursor selecting [anchor, head) (word or line drags).
    void setSelection(size_t anchor, size_t head);
    // Another cursor, which becomes the primary one (Alt+click).
    void addCursor(size_t offset);
    // A cursor on the line above the first / below the last, at the same
    // column as the primary one (kept across shorter lines, as in moveLines).
    void addCursorAbove();
    void addCursorBelow();
    // Back to just the primary cursor (Escape).
    void keepPrimaryCursor();

    // --- Editing ---
    // Each edit replaces every cursor's selection. Line breaks in `text`
    // become the file's own.
    void type(std::string_view text); // typing: grouped for undo
    // A group of its own. If there are several cursors and `text` has
    // exactly one line per cursor, each cursor gets its own line (pasting
    // what several cursors copied).
    void paste(std::string_view text);
    void newline();     // a line break, then the current line's indentation
    void insertTab();   // spaces to the next tab stop
    void deleteBackward(); // the selection, else the character before
    void deleteForward();  // the selection, else the character after
    void deleteWordBackward();
    void deleteWordForward();
    void deleteSelections(); // for cut
    // The selected text, one selection per line, for copying ("" if
    // nothing is selected).
    std::string selectedText() const;

    // --- Undo ---
    bool canUndo() const
    {
        return historyPosition > 0;
    }
    bool canRedo() const
    {
        return historyPosition < history.size();
    }
    bool undo();
    bool redo();

    // --- Saving ---
    bool modified() const
    {
        return state != savedState;
    }
    // Names the current text: changes with every edit, and undo brings the
    // old one back.
    uint64_t version() const
    {
        return state;
    }
    // What a save writes: a snapshot of the text (free to copy, and safe to
    // write from another thread while editing goes on).
    struct SaveSnapshot
    {
        buffer::Rope text;
        std::filesystem::path path;
        uint64_t state = 0;
    };
    // Also ends the current undo group, so undo can return to exactly the
    // saved text.
    SaveSnapshot snapshotForSave(const std::filesystem::path& path);
    // The snapshot is on disk: the buffer is unmodified if it hasn't been
    // edited since, and its path is the one saved to (Save As).
    void markSaved(const SaveSnapshot& snapshot);

    // For tests.
    size_t undoGroupCount() const
    {
        return history.size();
    }

private:
    enum class EditKind
    {
        Typing,
        Deleting,
        Other,
    };
    // One replacement, as the edit loop applies it.
    struct Edit
    {
        size_t start;
        size_t end;
        std::string text;
        bool primary;
    };
    // One replacement as it happened, for undo: at `offset` (valid when it
    // was applied, after the group's earlier changes), `removed` became
    // `inserted`.
    struct Change
    {
        size_t offset;
        std::string removed;
        std::string inserted;
    };
    struct CursorState
    {
        std::vector<Cursor> cursors;
        size_t primary = 0;
    };
    struct Group
    {
        std::vector<Change> changes;
        CursorState before;
        CursorState after;
        uint64_t stateBefore = 0;
        uint64_t stateAfter = 0;
        EditKind kind = EditKind::Other;
        std::chrono::steady_clock::time_point lastEdit;
    };

    char32_t characterAt(size_t offset) const;     // the character starting at offset
    char32_t characterBefore(size_t offset) const; // the character ending at offset
    size_t wordLeft(size_t offset) const;
    size_t wordRight(size_t offset) const;
    size_t lineIndentEnd(size_t line) const; // where the line's leading blanks end

    // Moves each cursor's head to `to(cursor)`; with `extend` the anchor
    // stays, else it follows.
    void moveEach(bool extend, const std::function<size_t(const Cursor&)>& to, bool keepGoal = false);
    // Adds a cursor on `line`, at the primary cursor's (goal) column.
    void addCursorOnLine(size_t line);
    // Sorts the cursors and merges any that overlap.
    void normalize();
    // Applies replacements (ascending, from the cursors), leaves a caret
    // after each inserted text, and records the group for undo.
    void apply(std::vector<Edit> edits, EditKind kind);
    // `spread`: one line of `text` to each cursor, if the counts match.
    void insert(std::string_view text, EditKind kind, bool spread);
    void deleteRanges(const std::function<TextRange(const Cursor&)>& range);
    void endGroup()
    {
        groupOpen = false;
    }
    void growWidest(size_t start, size_t end); // re-measure the lines over [start, end)
    std::string normalizeLineBreaks(std::string_view text) const;

    buffer::Rope rope;
    std::filesystem::path filePath;
    LineEnding ending;
    size_t tabs;
    size_t widest;
    Clock clock;

    std::vector<Cursor> cursorList = {Cursor{}};
    size_t primary = 0;

    std::vector<Group> history;
    size_t historyPosition = 0; // groups [0, historyPosition) are applied
    bool groupOpen = false;     // typing may still join the last group
    uint64_t state = 0;         // names the current text; every edit makes a new one
    uint64_t nextState = 1;
    uint64_t savedState = 0;
};

} // namespace osmium::editor
