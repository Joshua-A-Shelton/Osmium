#pragma once

// A JSON parser (spec §4.2, §10.2), for settings, keybindings and themes
// now, and for LSP and DAP messages later. Beyond standard JSON it takes
// comments (// and /* */) and trailing commas.

#include "core/Error.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace osmium {

class Json
{
public:
    using Array = std::vector<Json>;
    using Member = std::pair<std::string, Json>;
    using Object = std::vector<Member>; // in the order written

    // The error's message says where: "line 3, column 14: expected ','".
    static Result<Json> parse(std::string_view text);

    // Each returns null if the value is of another type.
    const bool* boolean() const
    {
        return std::get_if<bool>(&value);
    }
    const double* number() const
    {
        return std::get_if<double>(&value);
    }
    const std::string* string() const
    {
        return std::get_if<std::string>(&value);
    }
    const Array* array() const
    {
        return std::get_if<Array>(&value);
    }
    const Object* object() const
    {
        return std::get_if<Object>(&value);
    }
    bool isNull() const
    {
        return std::holds_alternative<std::monostate>(value);
    }
    // An object's member, or null if there's none (or it isn't an object).
    // If a key is written twice, the last one counts.
    const Json* find(std::string_view key) const;

    // The line it starts on, from 1: for messages about its contents.
    size_t line() const
    {
        return startLine;
    }

private:
    friend class JsonParser;

    std::variant<std::monostate, bool, double, std::string, Array, Object> value; // monostate: null
    size_t startLine = 1;
};

} // namespace osmium
