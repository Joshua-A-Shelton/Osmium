#pragma once

// An open file's colors (spec §8.4): what the parts of its lines are.
//
// Only the state each line starts in is kept (Lexer.h); the lines in sight
// are read again whenever they're drawn. After an edit, the states are found
// again from there down to where they're what they were before. A little of
// that is done at once, which is all there is to it for most files and edits.
// The rest is for a worker, on a snapshot, in parts: a line that isn't
// reached yet has no colors, or those from before the edit.

#include "buffer/Rope.h"
#include "editor/Buffer.h"
#include "editor/Lexer.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace osmium::editor {

// A number for each line. Changing the lines near where it was last changed
// is fast, however many there are.
class LineNumbers
{
public:
    size_t size() const
    {
        return before.size() + after.size();
    }
    uint32_t& operator[](size_t line)
    {
        return line < before.size() ? before[line] : after[size() - 1 - line];
    }
    void assign(size_t count, uint32_t number)
    {
        before.assign(count, number);
        after.clear();
    }
    // `added` lines with this number instead of the `removed` ones at `line`.
    void replace(size_t line, size_t removed, size_t added, uint32_t number);

private:
    std::vector<uint32_t> before;
    std::vector<uint32_t> after; // the last line first
};

class Highlighter : private TextWatcher
{
public:
    explicit Highlighter(Buffer& buffer); // which must outlive it
    ~Highlighter() override;
    Highlighter(const Highlighter&) = delete;
    Highlighter& operator=(const Highlighter&) = delete;

    // The file's language; null for none. Several files may share the lexer.
    void setLexer(std::shared_ptr<Lexer> lexer);
    const Language* language() const // null for none
    {
        return lexer ? &lexer->itsLanguage() : nullptr;
    }
    std::shared_ptr<Lexer> anotherLexer() const // for another thread; only if it has a language
    {
        return lexer->another();
    }

    // What a line of the text consists of; nothing if that isn't known (yet).
    // `text` is the line, or its beginning.
    void read(size_t line, std::string_view text, std::vector<Lexer::Token>& tokens);

    // --- Keeping up ---
    // Goes on finding states, for about so many bytes of text.
    void catchUp(size_t bytes);

    struct Work
    {
        buffer::Rope text;
        size_t line;
        Lexer::State state; // it starts in
        std::shared_ptr<Lexer> lexer;
    };
    struct Found
    {
        size_t line;
        std::vector<Lexer::State> after; // it, and those after it
        std::shared_ptr<Lexer> lexer;
    };
    // What's left to do. Nothing if there's nothing, or it's being done.
    std::optional<Work> startWork();
    static Found run(Work work); // on any thread
    void finish(Found found);

    // Another one when a line may look different without an edit.
    uint64_t version() const
    {
        return changes;
    }

private:
    void replaced(size_t offset, size_t removed, size_t inserted) override; // as TextWatcher
    void check(size_t line); // the state after it may be wrong
    // Notes the state after a line. Whether the next one is to be checked then.
    bool setAfter(size_t line, Lexer::State state);
    std::optional<size_t> firstToCheck();

    Buffer& buffer;
    std::shared_ptr<Lexer> lexer;

    // For each line the state it starts in, or `unknown`, and perhaps
    // `toCheck`. Before an unknown one, there's always one to check.
    static constexpr uint32_t toCheck = 1u << 31;
    static constexpr uint32_t unknown = Lexer::mostStates;
    LineNumbers lines;
    size_t checks = 0;     // how many lines are to be checked,
    size_t firstCheck = 0; // none of them before this one
    uint64_t changes = 0;

    std::shared_ptr<Lexer> workLexer; // kept for the next part
    bool working = false;
    size_t editedAt = 0; // since the work began, the first line that was
};

} // namespace osmium::editor
