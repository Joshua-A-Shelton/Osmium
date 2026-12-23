#pragma once

// Tells the parts of a text apart by a language's rules (spec §8.4), a line
// at a time. All a line needs to know of those before it is the state it
// starts in: which of the language's states it's in, and in which order they
// were entered. That's one number, so it can be kept for every line, and
// compared to see whether an edit made a difference further down.

#include "core/Regex.h"
#include "editor/Language.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace osmium::editor {

class LexerStates; // what the numbers stand for

// For one thread. It remembers what it learned about the rules, so it's worth
// keeping.
class Lexer
{
public:
    explicit Lexer(std::shared_ptr<const Language> language);
    ~Lexer();
    // For another thread. Their states mean the same.
    std::shared_ptr<Lexer> another() const;
    const Language& itsLanguage() const
    {
        return *language;
    }
    bool isLike(const Lexer& other) const // whether they do
    {
        return states == other.states;
    }

    using State = uint32_t;
    static constexpr State start = 0;             // at the start of a text
    static constexpr State mostStates = 1u << 20; // they're all below this
    // The rest of a longer line isn't looked at.
    static constexpr size_t longestLine = 20'000; // bytes

    struct Token
    {
        size_t end; // it begins where the one before ends
        TextKind kind;
        bool operator==(const Token&) const = default;
    };
    // Reads a line, without its line break (but a '\r' may be there), and
    // returns the state after it. `tokens`, if they're wanted, are what it
    // consists of, up to the longest line.
    State read(std::string_view line, State before, std::vector<Token>* tokens);

private:
    Lexer(std::shared_ptr<const Language> language, std::shared_ptr<LexerStates> shared);
    TextKind kindOf(const LanguageRule& rule, std::string_view line, size_t from, size_t to, TextKind usual);

    std::shared_ptr<const Language> language;
    std::shared_ptr<LexerStates> states;
    std::vector<std::optional<RegexSet>> rules; // of each state; nothing if it has none
    std::unordered_map<const LanguageRule*, RegexSet> before;
};

} // namespace osmium::editor
