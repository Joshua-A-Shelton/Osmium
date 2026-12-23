#include "editor/Document.h"

#include "core/File.h"
#include "core/Utf8.h"

#include <algorithm>
#include <string>
#include <system_error>

namespace osmium::editor {

LineCharacter nextCharacter(std::string_view line, size_t& offset, size_t column, size_t tabWidth)
{
    // Plain ASCII, most of any source file, without the full decoder.
    char byte = line[offset];
    if (static_cast<uint8_t>(byte) < 0x80 && byte != '\t' && byte != '\r')
    {
        ++offset;
        return {static_cast<char32_t>(byte), column, 1};
    }
    char32_t c = decodeUtf8(line, offset);
    size_t width = 1;
    if (c == U'\t')
    {
        width = tabWidth - column % tabWidth;
    }
    else if (c == U'\r' && offset == line.size())
    {
        width = 0;
    }
    return {c, column, width};
}

size_t columnsOf(std::string_view line, size_t tabWidth)
{
    size_t column = 0;
    size_t offset = 0;
    while (offset < line.size())
    {
        column += nextCharacter(line, offset, column, tabWidth).width;
    }
    return column;
}

std::string_view lineEndingText(LineEnding ending)
{
    return ending == LineEnding::Crlf ? "\r\n" : "\n";
}

Result<Document> loadDocument(const std::filesystem::path& path, size_t tabWidth)
{
    // Before reading: a change after that makes another one.
    FileStamp stamp = fileStamp(path).value_or(FileStamp{});
    Result<std::vector<std::byte>> bytes = readFile(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::string_view raw(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    Document document;
    document.encoding = buffer::encodingOf(raw);
    std::string converted;
    std::string_view text = buffer::decode(raw, document.encoding, converted);
    if (text.data() == converted.data())
    {
        *bytes = {}; // not both at once while the rope is built
    }
    document.path = path;
    document.stamp = stamp;
    std::error_code error;
    document.realPath = std::filesystem::canonical(path, error);
    document.text = buffer::Rope(text);
    size_t firstBreak = text.find('\n');
    if (firstBreak != std::string_view::npos && firstBreak > 0 && text[firstBreak - 1] == '\r')
    {
        document.lineEnding = LineEnding::Crlf;
    }
    document.indentation = findIndentation(text);
    size_t start = 0;
    while (start <= text.size())
    {
        size_t end = std::min(text.find('\n', start), text.size());
        document.widestLine = std::max(document.widestLine, columnsOf(text.substr(start, end - start), tabWidth));
        start = end + 1;
    }
    return document;
}

uint64_t hashOf(const buffer::Rope& text)
{
    uint64_t hash = 0xCBF29CE484222325; // FNV-1a
    for (std::string_view chunk : text.chunks(0, text.size()))
    {
        for (char c : chunk)
        {
            hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001B3;
        }
    }
    return hash;
}

} // namespace osmium::editor
