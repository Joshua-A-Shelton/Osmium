#include "buffer/TextSearch.h"

#include "core/Characters.h"
#include "core/Utf8.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <utility>

namespace osmium::buffer {

namespace {

// The text is copied out of the rope and searched in blocks of this size.
constexpr size_t blockSize = 256 * 1024;
constexpr size_t longestCharacter = 4; // bytes

// Every character becomes its small letter, in place: that's never longer or
// shorter, so offsets stay the same.
void foldText(std::string& text)
{
    for (size_t i = 0; i < text.size();)
    {
        uint8_t byte = static_cast<uint8_t>(text[i]);
        if (byte < 0x80)
        {
            text[i] = byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte + 32) : text[i];
            ++i;
            continue;
        }
        size_t end = i;
        char32_t c = decodeUtf8(text, end);
        if (char32_t folded = foldCase(c); folded != c)
        {
            std::string small;
            appendUtf8(small, folded);
            text.replace(i, end - i, small);
        }
        i = end;
    }
}

char32_t characterBefore(std::string_view text, size_t offset)
{
    size_t start = offset - 1;
    while (start > 0 && offset - start < longestCharacter && (static_cast<uint8_t>(text[start]) & 0xC0) == 0x80)
    {
        --start;
    }
    return decodeUtf8(text, start);
}

char32_t characterAt(std::string_view text, size_t offset)
{
    return decodeUtf8(text, offset);
}

// Whether a word goes on across this place.
bool isInsideWord(std::string_view text, size_t offset)
{
    return offset > 0 && offset < text.size() && isWordCharacter(characterBefore(text, offset)) &&
           isWordCharacter(characterAt(text, offset));
}

// `size`: the text's. `read` appends a part of it to a string.
template <class Read>
SearchResult search(size_t size, const Read& read, const SearchQuery& query, TextRange range,
                    const std::atomic<bool>& cancelled, size_t most)
{
    SearchResult result;
    std::string wanted = query.text;
    if (wanted.empty())
    {
        return result;
    }
    if (!query.matchCase)
    {
        foldText(wanted);
    }
    size_t end = std::min(range.end, size);
    std::string block;
    for (size_t position = range.start; position < end && !cancelled;)
    {
        // The matches that begin in this block. It's read a little further on
        // both sides: a match may go on in the next one, and for whole words
        // it takes the characters around.
        size_t from = position - std::min(position, longestCharacter);
        size_t blockEnd = std::min(end, position + blockSize);
        block.clear();
        read(from, std::min(size, blockEnd + wanted.size() + longestCharacter), block);
        if (!query.matchCase)
        {
            foldText(block);
        }
        std::string_view searched = std::string_view(block).substr(0, std::min(end, blockEnd + wanted.size() - 1) - from);
        size_t at = position - from;
        while ((at = searched.find(wanted, at)) != std::string_view::npos)
        {
            size_t matchEnd = at + wanted.size();
            if (query.wholeWords && (isInsideWord(block, at) || isInsideWord(block, matchEnd)))
            {
                ++at;
                continue;
            }
            if (result.matches.size() == most)
            {
                result.isCut = true;
                return result;
            }
            result.matches.push_back({from + at, from + matchEnd});
            at = matchEnd;
        }
        position = result.matches.empty() ? blockEnd : std::max(blockEnd, result.matches.back().end);
    }
    return result;
}

std::optional<Regex> regexFor(const SearchQuery& query)
{
    if (!query.isRegex || query.text.empty())
    {
        return std::nullopt;
    }
    Result<Regex> regex = Regex::compile(query.text, {.matchCase = query.matchCase, .wholeWords = query.wholeWords});
    return regex ? std::optional(std::move(*regex)) : std::nullopt;
}

} // namespace

// --- Searching --------------------------------------------------------------------

Searcher::Searcher(SearchQuery searchQuery) : query(std::move(searchQuery))
{
    if (std::optional<Regex> pattern = regexFor(query))
    {
        regex.emplace(*pattern);
    }
}

SearchResult Searcher::findAll(const Rope& text, TextRange range, const std::atomic<bool>& cancelled, size_t most)
{
    if (!query.isRegex)
    {
        auto read = [&](size_t start, size_t end, std::string& out) { text.appendText(start, end, out); };
        return search(text.size(), read, query, range, cancelled, most);
    }
    std::string block;
    size_t blockStart = 0;
    auto pieceAt = [&](size_t offset) -> RegexText::Piece {
        if (offset < blockStart || offset - blockStart >= block.size())
        {
            // It mostly goes on from there, but at times back a little.
            blockStart = offset - std::min(offset, blockSize / 4);
            block.clear();
            text.appendText(blockStart, std::min(text.size(), blockStart + blockSize), block);
        }
        return {block, blockStart};
    };
    return findPattern({text.size(), pieceAt}, range, cancelled, most);
}

SearchResult Searcher::findAll(std::string_view text, const std::atomic<bool>& cancelled, size_t most)
{
    if (!query.isRegex)
    {
        auto read = [&](size_t start, size_t end, std::string& out) { out += text.substr(start, end - start); };
        return search(text.size(), read, query, {0, text.size()}, cancelled, most);
    }
    auto pieceAt = [&](size_t) { return RegexText::Piece{text, 0}; };
    return findPattern({text.size(), pieceAt}, {0, text.size()}, cancelled, most);
}

SearchResult Searcher::findPattern(const RegexText& text, TextRange range, const std::atomic<bool>& cancelled,
                                   size_t most)
{
    SearchResult result;
    size_t end = std::min(range.end, text.size);
    for (size_t from = range.start; regex && from <= end;)
    {
        std::optional<RegexMatch> match = regex->find(text, from, end, cancelled);
        if (!match)
        {
            break;
        }
        from = match->end;
        if (match->start == match->end)
        {
            ++from;
            if (!result.matches.empty() && result.matches.back().end == match->start)
            {
                continue; // nothing, right after a match: it's a part of that one
            }
        }
        if (result.matches.size() == most)
        {
            result.isCut = true;
            break;
        }
        result.matches.push_back({match->start, match->end});
    }
    return result;
}

SearchResult findAll(const Rope& text, const SearchQuery& query, TextRange range, const std::atomic<bool>& cancelled,
                     size_t most)
{
    return Searcher(query).findAll(text, range, cancelled, most);
}

SearchResult findAll(std::string_view text, const SearchQuery& query, const std::atomic<bool>& cancelled, size_t most)
{
    return Searcher(query).findAll(text, cancelled, most);
}

const std::string& QueryCheck::problem(const SearchQuery& query)
{
    if (query != checked)
    {
        checked = query;
        found.clear();
        if (query.isRegex && !query.text.empty())
        {
            Result<Regex> regex = Regex::compile(query.text, {});
            found = regex ? "" : std::move(regex.error().message);
        }
    }
    return found;
}

// --- Replacing --------------------------------------------------------------------

Replacer::Replacer(const SearchQuery& query, std::string_view replacement, std::string_view lineBreak)
    : regex(regexFor(query))
{
    if (regex)
    {
        parse(replacement, lineBreak);
    }
    else
    {
        parts.push_back({std::string(replacement), std::nullopt});
    }
}

void Replacer::parse(std::string_view replacement, std::string_view lineBreak)
{
    std::string text;
    for (std::string_view rest = replacement; !rest.empty();)
    {
        if (rest.starts_with("$$") || rest.starts_with("\\\\"))
        {
            text += rest[0];
            rest.remove_prefix(2);
        }
        else if (rest.starts_with("\\n") || rest.starts_with("\\t"))
        {
            text += rest[1] == 'n' ? lineBreak : "\t";
            rest.remove_prefix(2);
        }
        else if (std::optional<size_t> group = parseGroup(rest))
        {
            usesGroups = usesGroups || *group > 0;
            parts.push_back({std::exchange(text, {}), group});
        }
        else
        {
            text += rest[0];
            rest.remove_prefix(1);
        }
    }
    parts.push_back({std::move(text), std::nullopt});
}

// Takes it from the start of `rest`, if there's one that the pattern has.
std::optional<size_t> Replacer::parseGroup(std::string_view& rest) const
{
    if (rest.size() < 2 || rest[0] != '$')
    {
        return std::nullopt;
    }
    bool isBraced = rest[1] == '{';
    std::string_view name = isBraced ? rest.substr(2, rest.find('}') - 2) : rest.substr(1, 2);
    size_t digits = std::min(name.find_first_not_of("0123456789"), name.size());
    if (isBraced && (rest.find('}') == std::string_view::npos || digits < name.size()))
    {
        std::optional<size_t> group = rest.contains('}') ? regex->groupNamed(name) : std::nullopt;
        rest.remove_prefix(group ? name.size() + 3 : 0);
        return group;
    }
    // Of $12 only the $1 counts if there's no group 12.
    for (size_t length = digits; length > 0; --length)
    {
        size_t group = 0;
        std::from_chars(name.data(), name.data() + length, group);
        if (group <= regex->groupCount() && length <= 4)
        {
            rest.remove_prefix(isBraced ? name.size() + 3 : length + 1);
            return group;
        }
        if (isBraced)
        {
            break;
        }
    }
    return std::nullopt;
}

std::string Replacer::textFor(const Rope& text, const TextRange& match) const
{
    if (parts.size() == 1)
    {
        return parts[0].text;
    }
    // With what's around it, as the pattern may have looked at that.
    size_t start = match.start - std::min<size_t>(match.start, 1);
    return textFor(text.text(start, std::min(text.size(), match.end + 1)), {match.start - start, match.end - start});
}

std::string Replacer::textFor(std::string_view text, const TextRange& match) const
{
    std::vector<std::optional<RegexMatch>> groups;
    if (usesGroups)
    {
        groups = regex->groups(text, {match.start, match.end});
    }
    else
    {
        groups.push_back(RegexMatch{match.start, match.end});
    }
    std::string result;
    for (const Part& part : parts)
    {
        result += part.text;
        if (part.group && groups[*part.group])
        {
            const RegexMatch& group = *groups[*part.group];
            result += text.substr(group.start, group.end - group.start);
        }
    }
    return result;
}

} // namespace osmium::buffer
