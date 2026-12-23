#pragma once

// How a file's text is written as bytes (spec §7.1). In memory it's always
// UTF-8: these turn a file's bytes into that, and back. Slow for large
// files, so they're for a worker.
//
// Every file comes back as the same bytes. What isn't valid UTF-8 is kept as
// it is. Half of a UTF-16 pair, which has no UTF-8 form, is kept as the three
// bytes that its number would have; decodeUtf8() takes those for one
// character, U+FFFD.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::buffer {

enum class Encoding : uint8_t
{
    Utf8, // or anything that isn't one of the others
    Utf8Bom,
    Utf16Le, // these always have a byte order mark
    Utf16Be,
};
constexpr Encoding allEncodings[] = {Encoding::Utf8, Encoding::Utf8Bom, Encoding::Utf16Le, Encoding::Utf16Be};

std::string_view encodingName(Encoding encoding); // "UTF-16 LE", for people
std::optional<Encoding> encodingNamed(std::string_view name);

// Told by the byte order mark a file starts with. UTF-16 has an even number of
// bytes: a file with another isn't taken for that.
Encoding encodingOf(std::string_view bytes);

// The text, without the byte order mark. `converted` is where it's put if it
// isn't in `bytes` as it is.
std::string_view decode(std::string_view bytes, Encoding encoding, std::string& converted);

// The bytes, with the byte order mark, as pieces one after another. The text
// is in pieces too, none of which may end inside a character. `converted` is
// where they're put if they aren't in `text` as they are.
std::vector<std::string_view> encode(std::span<const std::string_view> text, Encoding encoding,
                                     std::string& converted);

// Whether nothing is lost in going from one to the other: between UTF-8 and
// UTF-16, the text must be valid.
bool canConvert(std::span<const std::string_view> text, Encoding from, Encoding to);

} // namespace osmium::buffer
