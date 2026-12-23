#include "core/Characters.h"

#include "core/Utf8.h"

namespace osmium {

bool isWordCharacter(char32_t c)
{
    if (c < 0x80)
    {
        return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') || (c >= U'0' && c <= U'9') || c == U'_';
    }
    return c != 0xA0 && c != replacementCharacter; // 0xA0: a space that doesn't break lines
}

char32_t foldCase(char32_t c)
{
    auto within = [&](char32_t first, char32_t last) { return c >= first && c <= last; };
    if (c < 0x80)
    {
        return within(U'A', U'Z') ? c + 32 : c;
    }
    // Capitals in a row, with the small ones a fixed way after them.
    if ((within(0xC0, 0xDE) && c != 0xD7) || (within(0x391, 0x3A9) && c != 0x3A2) || within(0x410, 0x42F))
    {
        return c + 32;
    }
    if (within(0x400, 0x40F))
    {
        return c + 80;
    }
    // Capitals and small ones in turns: the capital is even here, ...
    if (within(0x100, 0x12F) || within(0x132, 0x137) || within(0x14A, 0x177) || within(0x460, 0x481) ||
        within(0x48A, 0x4BF) || within(0x4D0, 0x52F) || within(0x1E00, 0x1E95) || within(0x1EA0, 0x1EFF))
    {
        return c | 1;
    }
    // ... and odd here.
    if (within(0x139, 0x148) || within(0x179, 0x17E) || within(0x4C1, 0x4CE))
    {
        return c + (c & 1);
    }
    switch (c)
    {
    case 0x178: return 0xFF; // Y with two dots
    case 0x386: return 0x3AC; // Greek with accents
    case 0x388: return 0x3AD;
    case 0x389: return 0x3AE;
    case 0x38A: return 0x3AF;
    case 0x38C: return 0x3CC;
    case 0x38E: return 0x3CD;
    case 0x38F: return 0x3CE;
    case 0x3C2: return 0x3C3; // the sigma at the end of a word
    default: return c;
    }
}

} // namespace osmium
