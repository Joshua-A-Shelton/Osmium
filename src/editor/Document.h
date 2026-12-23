#pragma once

// A file's text and what the view needs to know about it. Loaded on a
// worker thread (spec §6.2) and handed to the main thread whole.

#include "buffer/Encoding.h"
#include "buffer/Rope.h"
#include "core/Error.h"
#include "core/File.h"
#include "editor/Indentation.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace osmium::editor {

// How the file ends its lines. Kept when saving (spec §5.1); new lines
// (Enter, pasted text) use it too.
enum class LineEnding
{
    Lf,   // "\n" (Linux, macOS)
    Crlf, // "\r\n" (Windows)
};

std::string_view lineEndingText(LineEnding ending);

struct Document
{
    std::filesystem::path path;
    buffer::Rope text;
    // Taken from the first line break (LF for a file with none).
    LineEnding lineEnding = LineEnding::Lf;
    buffer::Encoding encoding = buffer::Encoding::Utf8; // of the file; the text is UTF-8
    // The widest line, in columns (tabs expanded): how far the view may
    // scroll sideways. Measured when the file is loaded.
    size_t widestLine = 0;
    std::optional<FoundIndentation> indentation; // what its lines have
    // Of the file as it was read; and its real path, if it's reached by a
    // link. For noticing changes to it.
    FileStamp stamp;
    std::filesystem::path realPath;
};

// Reads the file and builds its rope. Slow for large files: call it on a
// worker, never on the main thread.
Result<Document> loadDocument(const std::filesystem::path& path, size_t tabWidth);

// The same number for the same text, and all but certainly another one for
// another. It goes through all of it, so it's for a worker too.
uint64_t hashOf(const buffer::Rope& text);

// How a line's characters are placed in columns. Loading (for the widest
// line) and drawing both go through nextCharacter, so they always agree.
//
// A tab reaches the next multiple of tabWidth. A '\r' that ends the text
// takes no column: it's the first half of a CRLF and isn't shown. Every
// other character takes one, including the U+FFFD that stands for each
// invalid byte (wide characters and combining marks wait for shaping).
struct LineCharacter
{
    char32_t character;
    size_t column; // where it starts
    size_t width;  // columns it takes
};

// Decodes the character at line[offset], moving offset past it, and places
// it at `column`. `line` must not include the line's '\n'.
LineCharacter nextCharacter(std::string_view line, size_t& offset, size_t column, size_t tabWidth);

// The column the whole line reaches.
size_t columnsOf(std::string_view line, size_t tabWidth);

} // namespace osmium::editor
