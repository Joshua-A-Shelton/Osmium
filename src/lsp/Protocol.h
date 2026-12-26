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

// A place in a file, where something is defined, say.
struct Location
{
    std::filesystem::path file;
    Range range;
    bool operator==(const Location&) const = default;
};
// The answer to textDocument/definition and the like: none, one or several.
std::vector<Location> readLocations(const Json& result);

// textDocument/hover: what's known about a name.
struct Hover
{
    std::string text; // Markdown, or plain
    std::optional<Range> range; // of the name
};
std::optional<Hover> readHover(const Json& result);

struct TextEdit
{
    Range range;
    std::string text;
};

// The answer to textDocument/rename: what's to change in each file.
struct FileEdits
{
    std::filesystem::path file;
    std::vector<TextEdit> edits; // in order
};
std::vector<FileEdits> readWorkspaceEdit(const Json& result);

// textDocument/completion: one thing that could be typed.
struct CompletionItem
{
    std::string label;  // to show; for a function with its parameters
    std::string filter; // what's typed is a part of this
    std::string type;   // what a function returns, say
    std::string documentation;
    int kind = 0; // a number the protocol has for functions, types and so on; 0 if it isn't said
    std::string text; // to insert
    bool isSnippet = false; // it has places in it to fill in: "f(${1:int a})"
    std::optional<Range> range; // what it replaces; else the word before the cursor
    std::vector<TextEdit> others; // to make elsewhere in the file: an #include, say
};
struct Completions
{
    std::vector<CompletionItem> items; // the best first
    bool isWhole = true; // else there are more, for another text before the cursor
};
Completions readCompletions(const Json& result);

// What a server says it can do, of what matters here.
struct ServerCapabilities
{
    PositionEncoding encoding = PositionEncoding::Utf16;
    bool takesChanges = false; // else it wants the whole text after each edit
    bool findsDefinitions = false;
    bool findsDeclarations = false;
    bool findsReferences = false;
    bool findsImplementations = false;
    bool renames = false;
    bool hovers = false;
    bool completes = false;
    std::string completionStarters; // what to ask after, besides the letters of a word
};
ServerCapabilities readCapabilities(const Json& initializeResult);

// The parameters of "initialize". `root` is empty if no folder is open.
Json initializeParameters(const std::filesystem::path& root);

Json toJson(Position position);
Json toJson(const Range& range);
// Text as it can be sent: bytes that aren't valid UTF-8 become a '?' each, so
// that all others stay where they are.
std::string validText(std::string text);

} // namespace osmium::lsp
