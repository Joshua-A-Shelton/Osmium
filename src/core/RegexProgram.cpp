#include "core/RegexProgram.h"

#include "core/Characters.h"
#include "core/Utf8.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <format>
#include <optional>
#include <system_error>
#include <utility>

namespace osmium::regex {

namespace {

constexpr size_t mostInstructions = 50'000;
constexpr uint32_t mostRepeats = 1000;
constexpr size_t deepestGroups = 200; // parsing and compiling go into each one by recursion
constexpr uint32_t noLimit = UINT32_MAX;
constexpr char32_t lastCharacter = 0x10FFFF;

// --- Sets of characters -----------------------------------------------------------

struct Range
{
    char32_t first;
    char32_t last;
};
// Once normalized: in order, and apart.
using CharacterSet = std::vector<Range>;

void normalize(CharacterSet& set)
{
    std::ranges::sort(set, {}, &Range::first);
    CharacterSet joined;
    for (const Range& range : set)
    {
        if (!joined.empty() && range.first <= joined.back().last + 1)
        {
            joined.back().last = std::max(joined.back().last, range.last);
        }
        else
        {
            joined.push_back(range);
        }
    }
    set = std::move(joined);
}

CharacterSet inverted(const CharacterSet& set)
{
    CharacterSet others;
    char32_t next = 0;
    for (const Range& range : set)
    {
        if (range.first > next)
        {
            others.push_back({next, range.first - 1});
        }
        next = range.last + 1;
    }
    if (next <= lastCharacter)
    {
        others.push_back({next, lastCharacter});
    }
    return others;
}

bool contains(const CharacterSet& set, char32_t c)
{
    auto range = std::ranges::lower_bound(set, c, {}, &Range::last);
    return range != set.end() && range->first <= c;
}

void add(CharacterSet& set, const CharacterSet& more)
{
    set.insert(set.end(), more.begin(), more.end());
}

CharacterSet digits()
{
    return {{U'0', U'9'}};
}

// As isWordCharacter() has it.
CharacterSet wordCharacters()
{
    return {{U'0', U'9'},   {U'A', U'Z'},   {U'_', U'_'},
            {U'a', U'z'},   {0x80, 0x9F},   {0xA1, replacementCharacter - 1},
            {replacementCharacter + 1, lastCharacter}};
}

CharacterSet blanks()
{
    return {{U'\t', U'\r'},   {U' ', U' '},     {0xA0, 0xA0},     {0x1680, 0x1680}, {0x2000, 0x200A},
            {0x2028, 0x2029}, {0x202F, 0x202F}, {0x205F, 0x205F}, {0x3000, 0x3000}, {0xFEFF, 0xFEFF}};
}

const CharacterSet lineBreaks = {{U'\n', U'\n'}, {U'\r', U'\r'}};

// Adds the capital letters for the small ones that are in it, and the other
// way round.
void ignoreCase(CharacterSet& set)
{
    struct Letter
    {
        char32_t capital;
        char32_t small;
    };
    static const std::vector<Letter> letters = [] {
        std::vector<Letter> all;
        for (char32_t c = 0; c < 0x2000; ++c) // foldCase() knows none beyond that
        {
            if (char32_t small = foldCase(c); small != c)
            {
                all.push_back({c, small});
            }
        }
        return all;
    }();
    normalize(set);
    CharacterSet more = set;
    for (const Letter& letter : letters)
    {
        if (contains(set, letter.capital))
        {
            more.push_back({letter.small, letter.small});
        }
    }
    normalize(more); // two capitals may have the same small letter
    CharacterSet all = more;
    for (const Letter& letter : letters)
    {
        if (contains(more, letter.small))
        {
            all.push_back({letter.capital, letter.capital});
        }
    }
    normalize(all);
    set = std::move(all);
}

// --- The pattern as a tree --------------------------------------------------------

struct Node
{
    enum class Kind
    {
        Set,
        Sequence, // empty: matches nothing at all, which is always there
        Either,
        Repeat,
        Group,
        Check,
    };
    Kind kind = Kind::Sequence;
    bool canBeEmpty = true;
    std::vector<uint32_t> children;
    CharacterSet set;
    Check check = Check::LineStart;
    uint32_t number = 0; // of the group
    uint32_t least = 0;  // repeats
    uint32_t most = 0;
    bool isLazy = false;
};

class Parser
{
public:
    Parser(std::string_view patternText, bool matchCase) : pattern(patternText), flags{!matchCase, false}
    {
    }

    // The root. Nothing if there's a problem.
    std::optional<uint32_t> parse()
    {
        uint32_t root = parseEither(0);
        if (problem.empty() && position < pattern.size())
        {
            fails("there's a ) without a ("); // that's all it stops at
        }
        if (!problem.empty())
        {
            return std::nullopt;
        }
        if (!spansLines)
        {
            // Unless the pattern asks for line breaks, \s and [^x] don't
            // match them either.
            for (Node& node : nodes)
            {
                removeLineBreaks(node.set);
            }
        }
        return root;
    }

    std::vector<Node> nodes;
    std::vector<std::string> groupNames;
    std::string problem;

private:
    bool ended() const
    {
        return position >= pattern.size();
    }
    bool take(std::string_view text)
    {
        if (!pattern.substr(position).starts_with(text))
        {
            return false;
        }
        position += text.size();
        return true;
    }
    uint32_t fails(std::string what)
    {
        if (problem.empty())
        {
            problem = std::move(what);
        }
        position = pattern.size(); // nothing goes on from here
        return 0;
    }

    static void removeLineBreaks(CharacterSet& set)
    {
        if (!set.empty())
        {
            set = inverted(set);
            add(set, lineBreaks);
            normalize(set);
            set = inverted(set);
        }
    }

    uint32_t addNode(Node node)
    {
        nodes.push_back(std::move(node));
        return static_cast<uint32_t>(nodes.size() - 1);
    }
    uint32_t addSet(CharacterSet set)
    {
        normalize(set);
        return addNode({.kind = Node::Kind::Set, .canBeEmpty = false, .children = {}, .set = std::move(set)});
    }
    uint32_t addCheck(Check check)
    {
        return addNode({.kind = Node::Kind::Check, .children = {}, .set = {}, .check = check});
    }
    uint32_t addCharacter(char32_t c)
    {
        CharacterSet set = {{c, c}};
        if (flags.ignoreCase)
        {
            ignoreCase(set);
        }
        return addSet(std::move(set));
    }
    uint32_t addSequence(std::vector<uint32_t> children)
    {
        if (children.size() == 1)
        {
            return children[0];
        }
        bool canBeEmpty = std::ranges::all_of(children, [&](uint32_t child) { return nodes[child].canBeEmpty; });
        return addNode({.kind = Node::Kind::Sequence, .canBeEmpty = canBeEmpty, .children = std::move(children), .set = {}});
    }
    uint32_t addRepeat(uint32_t child, uint32_t least, uint32_t most, bool isLazy)
    {
        return addNode({.kind = Node::Kind::Repeat,
                        .canBeEmpty = least == 0 || nodes[child].canBeEmpty,
                        .children = {child},
                        .set = {},
                        .least = least,
                        .most = most,
                        .isLazy = isLazy});
    }
    // A line feed, with the carriage return that may be before it.
    uint32_t addLineBreak()
    {
        spansLines = true;
        uint32_t carriageReturn = addRepeat(addSet({{U'\r', U'\r'}}), 0, 1, false);
        uint32_t lineFeed = addSet({{U'\n', U'\n'}});
        return addSequence({carriageReturn, lineFeed});
    }

    uint32_t parseEither(size_t depth)
    {
        std::vector<uint32_t> choices = {parseSequence(depth)};
        while (take("|"))
        {
            choices.push_back(parseSequence(depth));
        }
        if (choices.size() == 1 || !problem.empty())
        {
            return choices[0];
        }
        bool canBeEmpty = std::ranges::any_of(choices, [&](uint32_t choice) { return nodes[choice].canBeEmpty; });
        return addNode({.kind = Node::Kind::Either, .canBeEmpty = canBeEmpty, .children = std::move(choices), .set = {}});
    }

    uint32_t parseSequence(size_t depth)
    {
        std::vector<uint32_t> parts;
        while (!ended() && pattern[position] != '|' && pattern[position] != ')')
        {
            std::optional<uint32_t> part = parseOne(depth);
            if (part)
            {
                parts.push_back(parseRepeat(*part));
            }
        }
        return problem.empty() ? addSequence(std::move(parts)) : 0;
    }

    // --- Repeats ---
    std::optional<uint32_t> parseNumber()
    {
        size_t start = position;
        uint32_t number = 0;
        while (!ended() && pattern[position] >= '0' && pattern[position] <= '9')
        {
            number = std::min(number * 10 + static_cast<uint32_t>(pattern[position++] - '0'), mostRepeats + 1);
        }
        return position > start ? std::optional(number) : std::nullopt;
    }
    struct Count
    {
        uint32_t least;
        uint32_t most;
    };
    // Nothing if there's none; "{" may also be just that character.
    std::optional<Count> parseCount()
    {
        if (take("*"))
        {
            return Count{0, noLimit};
        }
        if (take("+"))
        {
            return Count{1, noLimit};
        }
        if (take("?"))
        {
            return Count{0, 1};
        }
        size_t start = position;
        if (take("{"))
        {
            if (std::optional<uint32_t> least = parseNumber())
            {
                if (take("}"))
                {
                    return Count{*least, *least};
                }
                if (take(","))
                {
                    uint32_t most = parseNumber().value_or(noLimit);
                    if (take("}"))
                    {
                        return Count{*least, most};
                    }
                }
            }
        }
        position = start;
        return std::nullopt;
    }
    uint32_t parseRepeat(uint32_t repeated)
    {
        size_t start = position;
        std::optional<Count> count = parseCount();
        if (!count)
        {
            return repeated;
        }
        std::string_view written = pattern.substr(start, position - start);
        if (count->least > mostRepeats || (count->most != noLimit && count->most > mostRepeats))
        {
            return fails(std::format("{} is too many: at most {}", written, mostRepeats));
        }
        if (count->most < count->least)
        {
            return fails(std::format("{} is the wrong way round", written));
        }
        bool isLazy = take("?");
        start = position;
        if (parseCount())
        {
            return fails(std::format("{} comes after another repeat", pattern.substr(start, position - start)));
        }
        return addRepeat(repeated, count->least, count->most, isLazy);
    }

    // --- One thing that may be repeated ---
    // Nothing for flags, and if there's a problem.
    std::optional<uint32_t> parseOne(size_t depth)
    {
        size_t start = position;
        if (parseCount())
        {
            fails(std::format("there's nothing for {} to repeat", pattern.substr(start, position - start)));
            return std::nullopt;
        }
        char32_t c = decodeUtf8(pattern, position);
        switch (c)
        {
        case U'(': return parseGroup(depth);
        case U'[': return parseBrackets();
        case U'\\': return parseEscape();
        case U'^': return addCheck(Check::LineStart);
        case U'$': return addCheck(Check::LineEnd);
        case U'.':
            if (flags.dotIsAll)
            {
                spansLines = true;
                return addSet({{0, lastCharacter}});
            }
            return addSet(inverted(lineBreaks));
        case U'\n': return addLineBreak();
        default: return addCharacter(c);
        }
    }

    std::optional<uint32_t> parseGroup(size_t depth)
    {
        if (depth >= deepestGroups)
        {
            return fails("there are too many groups in each other");
        }
        Flags before = flags; // what's set in the group ends with it
        uint32_t number = 0;
        if (!take("?"))
        {
            groupNames.emplace_back();
            number = static_cast<uint32_t>(groupNames.size());
        }
        else if (take("=") || take("!") || take("<=") || take("<!"))
        {
            return fails("looking ahead or behind, as with (?=, isn't supported");
        }
        else if (take("<") || take("P<"))
        {
            size_t end = pattern.find('>', position);
            std::string_view name = pattern.substr(position, end - position);
            if (end == std::string_view::npos || !isName(name))
            {
                return fails("a group's name has letters, digits and _, and > after it");
            }
            if (std::ranges::contains(groupNames, name))
            {
                return fails(std::format("there are two groups called {}", name));
            }
            position = end + 1;
            groupNames.emplace_back(name);
            number = static_cast<uint32_t>(groupNames.size());
        }
        else if (!take(":"))
        {
            parseFlags();
            if (take(")"))
            {
                return std::nullopt; // they're for what comes after it
            }
            if (!take(":"))
            {
                return fails("after (? there can be :, <name> or the flags i and s");
            }
        }
        uint32_t inside = parseEither(depth + 1);
        flags = before;
        if (!take(")"))
        {
            return fails("a ( isn't closed");
        }
        if (number == 0)
        {
            return inside;
        }
        return addNode({.kind = Node::Kind::Group,
                        .canBeEmpty = nodes[inside].canBeEmpty,
                        .children = {inside},
                        .set = {},
                        .number = number});
    }
    static bool isName(std::string_view name)
    {
        return !name.empty() && !(name[0] >= '0' && name[0] <= '9') &&
               std::ranges::all_of(name, [](char c) { return static_cast<uint8_t>(c) < 0x80 && isWordCharacter(static_cast<char32_t>(c)); });
    }
    void parseFlags()
    {
        bool on = true;
        while (true)
        {
            if (take("i"))
            {
                flags.ignoreCase = on;
            }
            else if (take("s"))
            {
                flags.dotIsAll = on;
            }
            else if (on && take("-"))
            {
                on = false;
            }
            else
            {
                return;
            }
        }
    }

    // --- Escapes and brackets ---
    std::optional<char32_t> parseHex(size_t length)
    {
        std::string_view text = pattern.substr(position, length);
        uint32_t value = 0;
        auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
        if (text.size() < length || length == 0 || error != std::errc() || end != text.data() + text.size() ||
            value > lastCharacter)
        {
            return std::nullopt;
        }
        position += length;
        return value;
    }
    // What's after a backslash, if it means the same in brackets and
    // outside: a set, or a single character, which is one of its own.
    struct Escape
    {
        CharacterSet set;
        bool isOne = false;
    };
    Escape parseCommonEscape()
    {
        auto one = [](char32_t c) { return Escape{{{c, c}}, true}; };
        if (ended())
        {
            fails("there's nothing after the \\");
            return {};
        }
        char32_t c = decodeUtf8(pattern, position);
        switch (c)
        {
        case U'd': return {digits()};
        case U'D': return {inverted(digits())};
        case U'w': return {wordCharacters()};
        case U'W': return {inverted(wordCharacters())};
        case U's': return {blanks()};
        case U'S': return {inverted(blanks())};
        case U'n': return one(U'\n');
        case U'r': return one(U'\r');
        case U't': return one(U'\t');
        case U'f': return one(U'\f');
        case U'v': return one(U'\v');
        case U'0': return one(U'\0');
        case U'x':
        case U'u':
        {
            std::optional<char32_t> value;
            if (take("{"))
            {
                value = parseHex(std::min(pattern.find('}', position), pattern.size()) - position);
                value = take("}") ? value : std::nullopt;
            }
            else
            {
                value = parseHex(c == U'x' ? 2 : 4);
            }
            if (!value)
            {
                fails("a character's number is written as \\x41, \\u0041 or \\x{41}");
                return {};
            }
            return one(*value);
        }
        default: break;
        }
        if (c >= U'1' && c <= U'9')
        {
            fails(std::format("\\{}, for what a group matched, isn't supported", static_cast<char>(c)));
            return {};
        }
        if (c < 0x80 && isWordCharacter(c) && c != U'_')
        {
            fails(std::format("\\{} isn't supported", static_cast<char>(c)));
            return {};
        }
        return one(c);
    }

    std::optional<uint32_t> parseEscape()
    {
        if (take("b"))
        {
            return addCheck(Check::WordEdge);
        }
        if (take("B"))
        {
            return addCheck(Check::NoWordEdge);
        }
        Escape escape = parseCommonEscape();
        if (!problem.empty())
        {
            return std::nullopt;
        }
        if (escape.isOne && escape.set[0].first == U'\n')
        {
            return addLineBreak();
        }
        if (escape.isOne)
        {
            spansLines = spansLines || escape.set[0].first == U'\r';
            return addCharacter(escape.set[0].first);
        }
        return addSet(std::move(escape.set));
    }

    Escape parseInBrackets()
    {
        if (take("\\"))
        {
            return take("b") ? Escape{{{U'\b', U'\b'}}, true} : parseCommonEscape();
        }
        if (pattern.substr(position).starts_with("[:") && pattern.find(":]", position) != std::string_view::npos)
        {
            fails("names like [:alpha:] aren't supported");
            return {};
        }
        char32_t c = decodeUtf8(pattern, position);
        return {{{c, c}}, true};
    }

    std::optional<uint32_t> parseBrackets()
    {
        bool isInverted = take("^");
        CharacterSet set;
        bool hasLineBreak = false;
        for (bool isFirst = true; isFirst || !take("]"); isFirst = false) // a ] at the start is a character
        {
            if (ended())
            {
                return fails("a [ isn't closed");
            }
            size_t start = position;
            Escape from = parseInBrackets();
            size_t dash = position;
            if (problem.empty() && take("-") && !ended() && pattern[position] != ']')
            {
                Escape to = parseInBrackets();
                if (problem.empty() && (!from.isOne || !to.isOne || to.set[0].first < from.set[0].first))
                {
                    return fails(std::format("{} isn't a range", pattern.substr(start, position - start)));
                }
                if (problem.empty())
                {
                    from.set[0].last = to.set[0].first;
                }
            }
            else if (problem.empty())
            {
                position = dash; // no range: the dash is a character
            }
            if (!problem.empty())
            {
                return std::nullopt;
            }
            char32_t c = from.set[0].first;
            hasLineBreak = hasLineBreak || (from.isOne && (c == U'\n' || c == U'\r'));
            add(set, from.set);
        }
        if (flags.ignoreCase)
        {
            ignoreCase(set);
        }
        if (isInverted)
        {
            // [^\n] is meant to stay in its line, also where that ends with "\r\n".
            if (hasLineBreak)
            {
                add(set, lineBreaks);
            }
            normalize(set);
            return addSet(inverted(set));
        }
        spansLines = spansLines || hasLineBreak;
        return addSet(std::move(set));
    }

    std::string_view pattern;
    size_t position = 0;
    struct Flags
    {
        bool ignoreCase;
        bool dotIsAll; // the dot matches line breaks too
    };
    Flags flags;
    bool spansLines = false; // it says so, with a line break or (?s)
};

// --- The tree as a program --------------------------------------------------------

// The bytes of characters in a range, for as many as have the same number of
// bytes and any of each byte's values: from first to last.
struct ByteRange
{
    uint8_t low;
    uint8_t high;
};
using ByteRanges = std::vector<ByteRange>;

void splitToBytes(char32_t first, char32_t last, std::vector<ByteRanges>& out)
{
    for (char32_t most : {0x7F, 0x7FF, 0xFFFF})
    {
        if (first <= most && last > most)
        {
            splitToBytes(first, most, out);
            splitToBytes(most + 1, last, out);
            return;
        }
    }
    if (last >= 0x80)
    {
        // Each later byte has 6 bits. Those after the first byte that
        // differs must go from the lowest to the highest value.
        for (char32_t low = 0x3F; low < last; low = low << 6 | 0x3F)
        {
            if ((first & ~low) == (last & ~low))
            {
                break;
            }
            if ((first & low) != 0)
            {
                splitToBytes(first, first | low, out);
                splitToBytes((first | low) + 1, last, out);
                return;
            }
            if ((last & low) != low)
            {
                splitToBytes(first, (last & ~low) - 1, out);
                splitToBytes(last & ~low, last, out);
                return;
            }
        }
    }
    std::string low;
    std::string high;
    appendUtf8(low, first);
    appendUtf8(high, last);
    ByteRanges bytes;
    for (size_t i = 0; i < low.size(); ++i)
    {
        bytes.push_back({static_cast<uint8_t>(low[i]), static_cast<uint8_t>(high[i])});
    }
    out.push_back(std::move(bytes));
}

// Written from the end to the start, as each instruction has the place of
// what comes after it.
class Writer
{
public:
    Writer(const std::vector<Node>& tree, bool isBackward) : nodes(tree)
    {
        program.isBackward = isBackward;
    }

    // Nothing if it's too large.
    std::optional<Program> write(uint32_t root)
    {
        uint32_t end = add({.kind = Instruction::Kind::Match});
        program.start = write(root, end);
        // To begin later, it goes past any byte: but only if it can't here.
        uint32_t loop = add({.kind = Instruction::Kind::Split, .next = program.start});
        program.code[loop].other = addBytes({{0, 0xFF}}, loop);
        program.searchStart = loop;
        return isTooLarge() ? std::nullopt : std::optional(std::move(program));
    }

private:
    bool isTooLarge() const
    {
        return program.code.size() > mostInstructions;
    }
    uint32_t add(Instruction instruction)
    {
        program.code.push_back(instruction);
        return static_cast<uint32_t>(program.code.size() - 1);
    }
    uint32_t addSplit(uint32_t next, uint32_t other)
    {
        return add({.kind = Instruction::Kind::Split, .next = next, .other = other});
    }
    uint32_t addBytes(ByteRanges bytes, uint32_t next)
    {
        if (!program.isBackward)
        {
            std::ranges::reverse(bytes);
        }
        for (const ByteRange& byte : bytes)
        {
            next = add({.kind = Instruction::Kind::Byte, .low = byte.low, .high = byte.high, .next = next});
        }
        return next;
    }

    // Each returns where it begins.
    uint32_t write(uint32_t index, uint32_t next)
    {
        const Node& node = nodes[index];
        if (isTooLarge())
        {
            return next;
        }
        switch (node.kind)
        {
        case Node::Kind::Set: return writeSet(node.set, next);
        case Node::Kind::Check: return add({.kind = Instruction::Kind::Check, .check = node.check, .next = next});
        case Node::Kind::Repeat: return writeRepeat(node, next);
        case Node::Kind::Group:
            if (program.isBackward)
            {
                return write(node.children[0], next); // it isn't for groups
            }
            next = add({.kind = Instruction::Kind::Mark, .next = next, .other = 2 * node.number + 1});
            next = write(node.children[0], next);
            return add({.kind = Instruction::Kind::Mark, .next = next, .other = 2 * node.number});
        case Node::Kind::Either:
        {
            uint32_t start = write(node.children.back(), next);
            for (size_t i = node.children.size() - 1; i-- > 0;)
            {
                start = addSplit(write(node.children[i], next), start);
            }
            return start;
        }
        case Node::Kind::Sequence: break;
        }
        for (size_t i = 0; i < node.children.size(); ++i)
        {
            next = write(node.children[program.isBackward ? i : node.children.size() - 1 - i], next);
        }
        return next;
    }

    uint32_t writeSet(const CharacterSet& set, uint32_t next)
    {
        std::vector<ByteRanges> all;
        for (const Range& range : set)
        {
            splitToBytes(range.first, range.last, all);
        }
        if (all.empty())
        {
            return add({.kind = Instruction::Kind::Byte, .low = 1, .high = 0, .next = next}); // never matches
        }
        uint32_t start = addBytes(all[0], next);
        for (size_t i = 1; i < all.size(); ++i)
        {
            start = addSplit(addBytes(all[i], next), start);
        }
        return start;
    }

    // The way into what's repeated or the way past it, in the order that's
    // preferred.
    uint32_t addChoice(const Node& repeat, uint32_t in, uint32_t past)
    {
        return repeat.isLazy ? addSplit(past, in) : addSplit(in, past);
    }

    uint32_t writeRepeat(const Node& node, uint32_t next)
    {
        uint32_t child = node.children[0];
        uint32_t copies = node.least;
        uint32_t start = next;
        if (node.most == noLimit)
        {
            // Once or more: the choice is after it.
            uint32_t choice = addSplit(0, 0);
            start = write(child, choice);
            program.code[choice].next = node.isLazy ? next : start;
            program.code[choice].other = node.isLazy ? start : next;
            if (copies == 0)
            {
                return addChoice(node, start, next);
            }
            --copies;
        }
        else
        {
            for (uint32_t i = node.least; i < node.most && !isTooLarge(); ++i)
            {
                start = addChoice(node, write(child, start), next);
            }
        }
        for (uint32_t i = 0; i < copies && !isTooLarge(); ++i)
        {
            start = write(child, start);
        }
        return start;
    }

    const std::vector<Node>& nodes;
    Program program;
};

constexpr std::array<Beside, 256> besideOfByte = [] {
    std::array<Beside, 256> all = {};
    for (size_t i = 0; i < 256; ++i)
    {
        bool isWord = (i >= '0' && i <= '9') || (i >= 'A' && i <= 'Z') || (i >= 'a' && i <= 'z') || i == '_' || i >= 0xC0;
        all[i] = i == '\n'                 ? Beside::LineFeed
                 : i == '\r'               ? Beside::CarriageReturn
                 : i >= 0x80 && i <= 0xBF ? Beside::LaterByte
                 : isWord                  ? Beside::Word
                                           : Beside::Other;
    }
    return all;
}();

} // namespace

Beside besideOf(uint8_t byte)
{
    return besideOfByte[byte];
}

bool holds(Check check, Beside before, Beside after)
{
    auto isWord = [](Beside side) { return side == Beside::Word || side == Beside::LaterByte; };
    switch (check)
    {
    case Check::LineStart: return before == Beside::Nothing || before == Beside::LineFeed;
    case Check::LineEnd:
        return after == Beside::Nothing || after == Beside::CarriageReturn ||
               (after == Beside::LineFeed && before != Beside::CarriageReturn);
    case Check::WordEdge: return isWord(before) != isWord(after);
    case Check::NoWordEdge: return isWord(before) == isWord(after);
    case Check::NotInWord: return !isWord(before) || !isWord(after);
    case Check::CharacterStart:
        return after != Beside::LaterByte && !(before == Beside::CarriageReturn && after == Beside::LineFeed);
    }
    return false;
}

Program anyOf(const std::vector<const Program*>& programs)
{
    Program any;
    std::vector<uint32_t> starts;
    for (uint32_t i = 0; i < programs.size(); ++i)
    {
        uint32_t first = static_cast<uint32_t>(any.code.size());
        starts.push_back(first + programs[i]->start);
        for (Instruction instruction : programs[i]->code)
        {
            instruction.next += first;
            if (instruction.kind == Instruction::Kind::Split)
            {
                instruction.other += first;
            }
            else if (instruction.kind == Instruction::Kind::Match)
            {
                instruction.other = i;
            }
            any.code.push_back(instruction);
        }
    }
    uint32_t start = starts.back();
    for (size_t i = starts.size() - 1; i-- > 0;)
    {
        any.code.push_back({.kind = Instruction::Kind::Split, .next = starts[i], .other = start});
        start = static_cast<uint32_t>(any.code.size() - 1);
    }
    any.start = start;
    any.searchStart = start;
    return any;
}

Result<Programs> compile(std::string_view pattern, bool matchCase, bool wholeWords)
{
    Parser parser(pattern, matchCase);
    std::optional<uint32_t> root = parser.parse();
    if (!root)
    {
        return fail(ErrorCode::InvalidData, std::move(parser.problem));
    }
    // What's around it, to begin with a check.
    auto wrap = [&](Check check, bool atEndToo) {
        auto addCheck = [&] {
            parser.nodes.push_back({.kind = Node::Kind::Check, .children = {}, .set = {}, .check = check});
            return static_cast<uint32_t>(parser.nodes.size() - 1);
        };
        std::vector<uint32_t> parts = {addCheck(), *root};
        if (atEndToo)
        {
            parts.push_back(addCheck());
        }
        parser.nodes.push_back({.kind = Node::Kind::Sequence,
                                .canBeEmpty = parser.nodes[*root].canBeEmpty,
                                .children = std::move(parts),
                                .set = {}});
        root = static_cast<uint32_t>(parser.nodes.size() - 1);
    };
    if (wholeWords)
    {
        wrap(Check::NotInWord, true);
    }
    if (parser.nodes[*root].canBeEmpty)
    {
        wrap(Check::CharacterStart, false); // where there is a character, it takes whole ones anyway
    }
    std::optional<Program> forward = Writer(parser.nodes, false).write(*root);
    std::optional<Program> backward = Writer(parser.nodes, true).write(*root);
    if (!forward || !backward)
    {
        return fail(ErrorCode::InvalidData, "it repeats too much");
    }
    return Programs{std::move(*forward), std::move(*backward), parser.groupNames.size(), std::move(parser.groupNames)};
}

} // namespace osmium::regex
