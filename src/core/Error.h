#pragma once

// Osmium's error type (spec §11). Fallible functions return Result<T>, which
// is std::expected<T, Error>: either the value or an Error, never both.
// Osmium is built without exceptions, so this is the only way errors travel.

#include <expected>
#include <string>
#include <utility>

namespace osmium {

// What kind of thing failed. Callers branch on the code; the message is for
// people (logs, notifications). Values are added as modules need them.
enum class ErrorCode
{
    Platform, // the windowing layer (SDL) failed
    Graphics, // Slag failed, or no usable GPU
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

} // namespace osmium
