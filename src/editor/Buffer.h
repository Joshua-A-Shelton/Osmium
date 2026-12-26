#pragma once

// An open file being edited (spec §7, §10.5): its text, its undo history,
// and whether it matches what was last saved.
//
// It has no cursors of its own: each tab showing the file has a TextState
// (TextState.h) with those, and edits are made through it. The buffer tells
// the file's other TextStates about every change, so their cursors stay on
// the same text.
//
// GPU-free and window-free, so all of it is unit tested.
//
// Offsets are byte offsets into the UTF-8 text, and always lie on a
// character boundary: never inside a UTF-8 sequence, and never between the
// '\r' and '\n' of a CRLF (which the cursor treats as one character).

#include "buffer/Rope.h"
#include "buffer/TextSearch.h"
#include "editor/Document.h"
#include "editor/TextDiff.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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

using buffer::TextRange;

// A TextState's cursors, as undo keeps them.
struct CursorState
{
    std::vector<Cursor> cursors = {Cursor{}};
    size_t primary = 0; // the one most recently placed
};

class TextState;

// Hears about every change to a text, as it's made: at `offset`, so many
// bytes were replaced by so many others. The text is already changed then.
class TextWatcher
{
public:
    virtual void replaced(size_t offset, size_t removed, size_t inserted) = 0;

protected:
    virtual ~TextWatcher() = default;
};

class Buffer
{
public:
    using Clock = std::function<std::chrono::steady_clock::time_point()>;

    // `clock` is for tests (undo groups depend on pauses in typing).
    explicit Buffer(Document document, size_t tabWidth = 4, Clock clock = std::chrono::steady_clock::now);
    Buffer(const Buffer&) = delete; // its TextStates refer to it
    Buffer& operator=(const Buffer&) = delete;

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
    // What one level of indentation is: as the file has it, or if its lines
    // don't say, these spaces or a tab.
    Indentation indentation() const
    {
        bool useTabs = ownIndentation ? ownIndentation->tabs : !spacesUsually;
        return {.tabs = useTabs, .width = ownIndentation && !useTabs ? ownIndentation->width : tabs};
    }
    void setIndentation(const FoundIndentation& chosen)
    {
        ownIndentation = chosen;
    }
    void setSpacesUsually(bool on)
    {
        spacesUsually = on;
    }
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
    // The name (letters, digits and _) that's there or ends there. Empty if there's none.
    TextRange nameRangeAt(size_t offset) const;
    // Where Ctrl+Left and Ctrl+Right go.
    size_t wordLeft(size_t offset) const;
    size_t wordRight(size_t offset) const;
    size_t lineIndentEnd(size_t line) const; // where the line's leading blanks end

    // --- Undo ---
    // The history is the file's, whichever tab the edits were made in.
    // TextState has undo() and redo().
    bool canUndo() const
    {
        return historyPosition > 0;
    }
    bool canRedo() const
    {
        return historyPosition < history.size();
    }

    // --- Saving ---
    // Whether there's something to lose.
    bool modified() const
    {
        return hasEdits() || !diskMatches;
    }
    // Whether the text, or its encoding, differs from what was last read or
    // written.
    bool hasEdits() const
    {
        return (trial ? trial->state : state) != savedState || fileEncoding != savedEncoding;
    }
    // What the file is written in. Changing it isn't part of the undo history.
    buffer::Encoding encoding() const
    {
        return fileEncoding;
    }
    void setEncoding(buffer::Encoding encoding)
    {
        fileEncoding = encoding;
    }
    // Whether that is still what's on disk: not if the file was deleted, or
    // changed by another program. Returns what it was before.
    bool setDiskMatches(bool matches)
    {
        return std::exchange(diskMatches, matches);
    }
    // Takes over what another program wrote: `changes` lead there from the
    // text as it is now, which must have no edits. Every cursor and view stays
    // where it is, as far as possible, and it can be undone.
    void reload(std::vector<Replacement> changes, buffer::Encoding encoding);
    // The same for text that hasn't been saved: an edit, but nobody's cursor
    // made it.
    void edit(std::vector<Replacement> changes);

    // --- Trying something out ---
    // Edits that aren't part of the undo history, nor to be saved: they're there
    // only until endTrying(), or until the text is really edited, by anybody.
    // The cursors of `by` stay at their offsets.
    void tryOut(TextState& by, std::vector<Replacement> replacements);
    // The text and all cursors are what they were before.
    void endTrying();
    const buffer::Rope& textToKeep() const // without it
    {
        return trial ? trial->text : rope;
    }
    uint64_t versionToKeep() const
    {
        return trial ? trial->state : version();
    }
    bool isTrying() const
    {
        return trial.has_value();
    }

    // The watcher must be taken off before this goes.
    void watch(TextWatcher& watcher)
    {
        watchers.push_back(&watcher);
    }
    void unwatch(TextWatcher& watcher)
    {
        std::erase(watchers, &watcher);
    }
    // Views and the like don't edit it then. (What the disk has is still taken over.)
    bool isReadOnly() const
    {
        return readOnly;
    }
    void setReadOnly(bool on)
    {
        readOnly = on;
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
        buffer::Encoding encoding = buffer::Encoding::Utf8;
    };
    // Also ends the current undo group, so undo can return to exactly the
    // saved text.
    SaveSnapshot snapshotForSave(const std::filesystem::path& path);
    // The snapshot is on disk: the buffer is unmodified if it hasn't been
    // edited since, and its path is the one saved to (Save As).
    void markSaved(const SaveSnapshot& snapshot);
    // The file, or a folder it's in, has been renamed.
    void setPath(const std::filesystem::path& path)
    {
        filePath = path;
    }

    // Edits of one kind made in a row are one group for undo, but Other ones
    // are a group each.
    enum class EditKind
    {
        Typing,
        Deleting,
        Other,
    };

    // For tests.
    size_t undoGroupCount() const
    {
        return history.size();
    }

private:
    friend class TextState; // edits, and is told about others' edits

    // One replacement of an edit; `primary`: made by the primary cursor.
    struct Edit
    {
        size_t start;
        size_t end;
        std::string text;
        bool primary;
        // Where the cursor is in the text afterwards, if not at its end.
        std::optional<Cursor> cursor = {};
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
    struct Group
    {
        std::vector<Change> changes;
        // None for a reload, which nobody's cursors made.
        std::optional<CursorState> before;
        std::optional<CursorState> after;
        uint64_t stateBefore = 0;
        uint64_t stateAfter = 0;
        EditKind kind = EditKind::Other;
        std::chrono::steady_clock::time_point lastEdit;
    };

    char32_t characterAt(size_t offset) const;     // the character starting at offset
    char32_t characterBefore(size_t offset) const; // the character ending at offset

    // Applies replacements (ascending) made in `by`, whose cursors become a
    // caret after each inserted text (or as the edit has it), and records them for undo.
    void apply(TextState& by, std::vector<Edit> edits, EditKind kind);
    // Replaces several ranges (ascending, apart) as one edit, each by the
    // text for its index. The cursors, those of `by` too, stay where they are
    // in the text.
    void replaceAll(TextState& by, std::span<const TextRange> ranges,
                    const std::function<std::string(size_t index)>& textFor);
    // Makes replacements (ascending) that aren't any cursor's.
    // `by` as in replace().
    std::vector<Change> replaceEach(std::vector<Replacement> replacements, const TextState* by = nullptr);
    // Adds an edit that was made to the history, as a group of its own. Its
    // states, kind and time are filled in here.
    void addGroup(Group group);
    // Takes back, or makes again, one group. `by` gets the cursors that go
    // with it, even if it was made in another tab.
    bool undo(TextState& by);
    bool redo(TextState& by);
    // Replaces `length` bytes at `offset`, and shifts the cursors of every
    // TextState but `by`, or for a reload (null), of every one.
    void replace(const TextState* by, size_t offset, size_t length, std::string_view text);
    // After the last replace() of an edit: puts every cursor in order.
    void settleCursors();
    // The nearest offset at or before this one that isn't inside a
    // character. Joining two pieces of text can put one there.
    size_t snapToBoundary(size_t offset) const;
    // The last group, whose cursors `by` has changed since, is done. With
    // `joins`, it's one with the group before it.
    void finishPaste(const TextState& by, bool joins);
    // Typing in `by` won't join the last group any more.
    void endGroup(const TextState& by)
    {
        groupOwner = groupOwner == &by ? nullptr : groupOwner;
    }
    // Measures the lines that changes made in ascending order are in, each
    // line once. `undone`: they have been taken back.
    void measure(std::span<const Change> changes, bool undone);
    static bool isAscending(std::span<const Change> changes);
    void findLineEnding(); // after a reload, or taking one back
    std::string normalizeLineBreaks(std::string_view text) const;

    buffer::Rope rope;
    std::filesystem::path filePath;
    LineEnding ending;
    buffer::Encoding fileEncoding;
    buffer::Encoding savedEncoding;
    size_t tabs;
    size_t widest;
    std::optional<FoundIndentation> ownIndentation;
    bool spacesUsually = true;
    Clock clock;

    std::vector<TextState*> textStates; // every one on this buffer
    std::vector<TextWatcher*> watchers;

    struct Trial
    {
        std::vector<Change> changes;
        buffer::Rope text; // before it
        uint64_t state = 0; // the same
        std::vector<std::pair<TextState*, CursorState>> cursors;
    };
    std::optional<Trial> trial;

    std::vector<Group> history;
    size_t historyPosition = 0; // groups [0, historyPosition) are applied
    // Whose typing may still join the last group; null for no one's.
    const TextState* groupOwner = nullptr;
    uint64_t state = 0;         // names the current text; every edit makes a new one
    uint64_t nextState = 1;
    uint64_t savedState = 0;
    bool diskMatches = true;
    bool readOnly = false;
};

} // namespace osmium::editor
