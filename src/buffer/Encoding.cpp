#include "buffer/Encoding.h"

#include "core/Utf8.h"

#include <algorithm>
#include <cstddef>

namespace osmium::buffer {

namespace {

constexpr std::string_view utf8Mark = "\xEF\xBB\xBF";
constexpr std::string_view littleMark = "\xFF\xFE";
constexpr std::string_view bigMark = "\xFE\xFF";

bool isUtf16(Encoding encoding)
{
    return encoding == Encoding::Utf16Le || encoding == Encoding::Utf16Be;
}

std::string_view markOf(Encoding encoding)
{
    switch (encoding)
    {
    case Encoding::Utf8: break;
    case Encoding::Utf8Bom: return utf8Mark;
    case Encoding::Utf16Le: return littleMark;
    case Encoding::Utf16Be: return bigMark;
    }
    return "";
}

bool isHigh(char32_t unit)
{
    return unit >= 0xD800 && unit < 0xDC00;
}

bool isLow(char32_t unit)
{
    return unit >= 0xDC00 && unit < 0xE000;
}

// Half of a pair at text[offset], in its three bytes; or 0.
char32_t halfAt(std::string_view text, size_t offset)
{
    auto byte = [&](size_t i) { return static_cast<uint8_t>(text[offset + i]); };
    if (offset + 3 > text.size() || byte(0) != 0xED || (byte(1) & 0xE0) != 0xA0 || (byte(2) & 0xC0) != 0x80)
    {
        return 0;
    }
    return 0xD000u | (byte(1) & 0x3Fu) << 6 | (byte(2) & 0x3Fu);
}

} // namespace

std::string_view encodingName(Encoding encoding)
{
    switch (encoding)
    {
    case Encoding::Utf8: break;
    case Encoding::Utf8Bom: return "UTF-8 with BOM";
    case Encoding::Utf16Le: return "UTF-16 LE";
    case Encoding::Utf16Be: return "UTF-16 BE";
    }
    return "UTF-8";
}

std::optional<Encoding> encodingNamed(std::string_view name)
{
    auto found = std::ranges::find(allEncodings, name, encodingName);
    return found != std::end(allEncodings) ? std::optional(*found) : std::nullopt;
}

Encoding encodingOf(std::string_view bytes)
{
    using namespace std::string_view_literals;
    if (bytes.starts_with(utf8Mark))
    {
        return Encoding::Utf8Bom;
    }
    // UTF-32's mark starts like UTF-16's, but goes on with two zeros.
    if (bytes.size() % 2 == 0 && !bytes.starts_with("\xFF\xFE\0\0"sv))
    {
        return bytes.starts_with(littleMark) ? Encoding::Utf16Le
               : bytes.starts_with(bigMark)  ? Encoding::Utf16Be
                                             : Encoding::Utf8;
    }
    return Encoding::Utf8;
}

std::string_view decode(std::string_view bytes, Encoding encoding, std::string& converted)
{
    bytes.remove_prefix(markOf(encoding).size());
    if (!isUtf16(encoding))
    {
        return bytes;
    }
    size_t high = encoding == Encoding::Utf16Be ? 0 : 1; // which byte of the two is
    auto unitAt = [&](size_t i) {
        return static_cast<char32_t>(static_cast<uint8_t>(bytes[i + high]) << 8 |
                                     static_cast<uint8_t>(bytes[i + 1 - high]));
    };
    converted.clear();
    converted.reserve(bytes.size() / 2 + bytes.size() / 16); // enough for most source files
    for (size_t i = 0; i + 1 < bytes.size(); i += 2)
    {
        char32_t character = unitAt(i);
        if (character < 0x80)
        {
            converted += static_cast<char>(character);
            continue;
        }
        if (isHigh(character) && i + 3 < bytes.size() && isLow(unitAt(i + 2)))
        {
            character = 0x10000 + ((character - 0xD800) << 10) + (unitAt(i + 2) - 0xDC00);
            i += 2;
        }
        appendUtf8(converted, character); // for half a pair too
    }
    return converted;
}

std::vector<std::string_view> encode(std::span<const std::string_view> text, Encoding encoding,
                                     std::string& converted)
{
    if (!isUtf16(encoding))
    {
        std::vector<std::string_view> pieces(text.begin(), text.end());
        if (std::string_view mark = markOf(encoding); !mark.empty())
        {
            pieces.insert(pieces.begin(), mark);
        }
        return pieces;
    }
    size_t size = 0;
    for (std::string_view piece : text)
    {
        size += piece.size();
    }
    converted = markOf(encoding);
    converted.reserve(2 * size + converted.size()); // the most it can be
    auto add = [&](char32_t unit) {
        char low = static_cast<char>(unit & 0xFF);
        char high = static_cast<char>(unit >> 8);
        converted += encoding == Encoding::Utf16Be ? high : low;
        converted += encoding == Encoding::Utf16Be ? low : high;
    };
    for (std::string_view piece : text)
    {
        for (size_t offset = 0; offset < piece.size();)
        {
            if (char32_t half = halfAt(piece, offset))
            {
                add(half);
                offset += 3;
                continue;
            }
            char32_t character = decodeUtf8(piece, offset);
            if (character < 0x10000)
            {
                add(character);
                continue;
            }
            add(0xD800 + ((character - 0x10000) >> 10));
            add(0xDC00 + ((character - 0x10000) & 0x3FF));
        }
    }
    return {converted};
}

bool canConvert(std::span<const std::string_view> text, Encoding from, Encoding to)
{
    if (isUtf16(from) == isUtf16(to))
    {
        return true;
    }
    for (std::string_view piece : text)
    {
        for (size_t offset = 0; offset < piece.size();)
        {
            size_t start = offset;
            // The character U+FFFD itself is fine.
            if (decodeUtf8(piece, offset) == replacementCharacter &&
                piece.substr(start, offset - start) != "\xEF\xBF\xBD")
            {
                return false;
            }
        }
    }
    return true;
}

} // namespace osmium::buffer
