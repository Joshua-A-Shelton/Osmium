#pragma once

// The part of the Language Server Protocol (version 3.17) that Osmium uses, as
// plain structs, with what reads them from JSON (spec §8.1). And places in a
// text, which Osmium has as byte offsets and the protocol as line and
// character (§7.3).

#include "buffer/Rope.h"
#include "core/Json.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::lsp {

// What a "character" counts within a line.
enum class PositionEncoding
{
    Utf8, // bytes
    Utf16,
};

struct Position
{
    size_t line = 0;
    size_t character = 0;
    auto operator<=>(const Position&) const = default;
};
struct Range
{
    Position start;
    Position end;
    bool operator==(const Range&) const = default;
};

// `offset` must be on a character boundary.
Position positionOf(const buffer::Rope& text, size_t offset, PositionEncoding encoding);
// The nearest place there is, for one that's beyond a line's end or the text's.
size_t offsetOf(const buffer::Rope& text, Position position, PositionEncoding encoding);

// "file:///home/me/a%20file.cpp". The path must be absolute.
std::string uriOf(const std::filesystem::path& path);
// Empty if it isn't a file's.
std::filesystem::path pathOf(std::string_view uri);

enum class Severity
{
    Error = 1,
    Warning = 2,
    Information = 3,
    Hint = 4,
};

struct Diagnostic
{
    Range range;
    Severity severity = Severity::Error;
    std::string message;
    std::string source; // "clang", say; may be empty
    std::string code;   // the same
};

// textDocument/publishDiagnostics: all there are now for one file.
struct PublishedDiagnostics
{
    std::filesystem::path file;
    std::optional<int64_t> version; // of the text they're for
    std::vector<Diagnostic> diagnostics;
};
std::optional<PublishedDiagnostics> readDiagnostics(const Json& parameters);

// What a server says it can do, of what matters here.
struct ServerCapabilities
{
    PositionEncoding encoding = PositionEncoding::Utf16;
    bool takesChanges = false; // else it wants the whole text after each edit
};
ServerCapabilities readCapabilities(const Json& initializeResult);

// The parameters of "initialize". `root` is empty if no folder is open.
Json initializeParameters(const std::filesystem::path& root);

Json toJson(const Range& range);
// Text as it can be sent: bytes that aren't valid UTF-8 become a '?' each, so
// that all others stay where they are.
std::string validText(std::string text);

} // namespace osmium::lsp
