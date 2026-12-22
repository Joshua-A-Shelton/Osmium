#pragma once

// UTF-8 decoding and encoding (spec §6.3, core). Osmium keeps text as UTF-8 bytes and
// decodes only where it needs characters, such as for drawing.

#include <cstddef>
#include <string>
#include <string_view>

namespace osmium {

// Shown in place of bytes that aren't valid UTF-8.
constexpr char32_t replacementCharacter = U'�';

// Decodes the character starting at text[offset] and moves offset past
// it. Bytes that don't form a valid UTF-8 sequence (stray continuation
// bytes, truncated or overlong sequences, surrogates, values past
// U+10FFFF) decode one byte at a time as U+FFFD, so nothing is skipped and
// decoding always moves forward.
char32_t decodeUtf8(std::string_view text, size_t& offset);

// Appends a character to UTF-8 text. It must be a valid one (not a
// surrogate, at most U+10FFFF).
void appendUtf8(std::string& text, char32_t character);

} // namespace osmium
