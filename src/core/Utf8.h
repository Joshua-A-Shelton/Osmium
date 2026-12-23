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
// bytes, truncated or overlong sequences, values past U+10FFFF) decode one
// byte at a time as U+FFFD, so nothing is skipped and decoding always moves
// forward. A surrogate, half of a UTF-16 pair, isn't valid either, but its
// three bytes are one U+FFFD: that's how buffer/Encoding.h keeps those.
char32_t decodeUtf8(std::string_view text, size_t& offset);

// Appends a character to UTF-8 text. It must be a valid one (not a
// surrogate, except as above; at most U+10FFFF).
void appendUtf8(std::string& text, char32_t character);

} // namespace osmium
