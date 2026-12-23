#include "core/Utf8.h"

#include <cstdint>

namespace osmium {

char32_t decodeUtf8(std::string_view text, size_t& offset)
{
    uint8_t lead = static_cast<uint8_t>(text[offset]);
    if (lead < 0x80)
    {
        ++offset;
        return lead;
    }
    // The lead byte says how many bytes follow, and the smallest value a
    // sequence that long may hold (anything less is "overlong": it had a
    // shorter encoding, and accepting it would let one character be
    // spelled several ways).
    size_t length;
    char32_t value;
    char32_t smallest;
    if ((lead & 0xE0) == 0xC0)
    {
        length = 2;
        value = lead & 0x1F;
        smallest = 0x80;
    }
    else if ((lead & 0xF0) == 0xE0)
    {
        length = 3;
        value = lead & 0x0F;
        smallest = 0x800;
    }
    else if ((lead & 0xF8) == 0xF0)
    {
        length = 4;
        value = lead & 0x07;
        smallest = 0x10000;
    }
    else
    {
        ++offset; // a continuation byte, or a lead byte UTF-8 never uses
        return replacementCharacter;
    }
    if (offset + length > text.size())
    {
        ++offset;
        return replacementCharacter;
    }
    for (size_t i = 1; i < length; ++i)
    {
        uint8_t next = static_cast<uint8_t>(text[offset + i]);
        if ((next & 0xC0) != 0x80)
        {
            ++offset;
            return replacementCharacter;
        }
        value = (value << 6) | (next & 0x3F);
    }
    if (value < smallest || value > 0x10FFFF)
    {
        ++offset;
        return replacementCharacter;
    }
    offset += length;
    bool surrogate = value >= 0xD800 && value <= 0xDFFF;
    return surrogate ? replacementCharacter : value;
}

void appendUtf8(std::string& text, char32_t character)
{
    auto add = [&](char32_t byte) { text += static_cast<char>(byte); };
    if (character < 0x80)
    {
        add(character);
    }
    else if (character < 0x800)
    {
        add(0xC0 | character >> 6);
        add(0x80 | (character & 0x3F));
    }
    else if (character < 0x10000)
    {
        add(0xE0 | character >> 12);
        add(0x80 | (character >> 6 & 0x3F));
        add(0x80 | (character & 0x3F));
    }
    else
    {
        add(0xF0 | character >> 18);
        add(0x80 | (character >> 12 & 0x3F));
        add(0x80 | (character >> 6 & 0x3F));
        add(0x80 | (character & 0x3F));
    }
}

} // namespace osmium
