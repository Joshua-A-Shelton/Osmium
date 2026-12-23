#include "buffer/TextSearch.h"

#include "core/Characters.h"
#include "core/Utf8.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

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

} // namespace

SearchResult findAll(const Rope& text, const SearchQuery& query, TextRange range, const std::atomic<bool>& cancelled,
                     size_t most)
{
    auto read = [&](size_t start, size_t end, std::string& out) { text.appendText(start, end, out); };
    return search(text.size(), read, query, range, cancelled, most);
}

SearchResult findAll(std::string_view text, const SearchQuery& query, const std::atomic<bool>& cancelled, size_t most)
{
    auto read = [&](size_t start, size_t end, std::string& out) { out += text.substr(start, end - start); };
    return search(text.size(), read, query, {0, text.size()}, cancelled, most);
}

} // namespace osmium::buffer
