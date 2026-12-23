#pragma once

// What kind of character something is, as far as Osmium needs to know.

namespace osmium {

// Letters, digits, "_", and nearly everything beyond ASCII: other scripts'
// letters, for the most part.
bool isWordCharacter(char32_t c);

// The small letter for a capital one, for comparing without regard to case;
// anything else as it is. It knows the Latin, Greek and Cyrillic letters.
// In UTF-8 the result is always as long as `c` is.
char32_t foldCase(char32_t c);

} // namespace osmium
