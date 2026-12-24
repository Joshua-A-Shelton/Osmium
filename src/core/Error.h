#pragma once

// Osmium's error type (spec §11). Fallible functions return Result<T>, which
// is std::expected<T, Error>: either the value or an Error, never both.
// Osmium is built without exceptions, so this is the only way errors travel.

#include <cctype>
#include <expected>
#include <string>
#include <utility>

namespace osmium {

// What kind of thing failed. Callers branch on the code; the message is for
// people (logs, notifications). Values are added as modules need them.
enum class ErrorCode
{
    Platform,    // the windowing layer (SDL) failed
    Graphics,    // Slag failed, or no usable GPU
    FileSystem,  // a file couldn't be opened or read
    InvalidData, // a file's contents are malformed (e.g. a broken font)
    NotFound,    // a program that was to be started isn't there
    Unsupported, // valid data in a form Osmium doesn't handle yet
};

struct Error
{
    ErrorCode code;
    std::string message; // says what failed and, where known, why
};

template <class T>
using Result = std::expected<T, Error>;

// Shorthand for returning a failure: `return fail(ErrorCode::Platform, "...")`.
inline std::unexpected<Error> fail(ErrorCode code, std::string message)
{
    return std::unexpected<Error>(Error{code, std::move(message)});
}

// Error messages are written lowercase, to read well inside other messages;
// shown on their own, they start with a capital.
inline std::string sentence(std::string text)
{
    if (!text.empty())
    {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    }
    return text;
}

} // namespace osmium
