#include "project/FileSearch.h"

#include "buffer/Encoding.h"
#include "core/File.h"

#include <algorithm>
#include <optional>
#include <vector>

namespace osmium::project {

namespace {

// Of a line, in bytes.
constexpr size_t longestText = 300;
constexpr size_t mostBefore = 60; // a match; more is cut
constexpr size_t keptBefore = 30; // then

constexpr size_t binaryCheck = 8000; // bytes

bool isInsideCharacter(std::string_view text, size_t offset)
{
    return offset < text.size() && (static_cast<uint8_t>(text[offset]) & 0xC0) == 0x80;
}

} // namespace

std::string_view FileMatches::textOf(size_t line) const
{
    size_t start = lines[line].textStart;
    size_t end = line + 1 < lines.size() ? lines[line + 1].textStart : text.size();
    return std::string_view(text).substr(start, end - start);
}

std::span<const buffer::TextRange> FileMatches::matchesOf(size_t line) const
{
    size_t start = lines[line].firstMatch;
    size_t end = line + 1 < lines.size() ? lines[line + 1].firstMatch : matches.size();
    return std::span(matches).subspan(start, end - start);
}

void addLine(FileMatches& found, std::string_view text, size_t lineStart, uint32_t number, size_t firstMatch)
{
    size_t match = firstMatch - lineStart;
    size_t start = std::min(text.find_first_not_of(" \t"), match);
    bool isCut = match - start > mostBefore;
    if (isCut)
    {
        start = match - keptBefore;
        while (isInsideCharacter(text, start))
        {
            ++start;
        }
    }
    size_t end = text.size() > start && text.back() == '\r' ? text.size() - 1 : text.size();
    if (end - start > longestText)
    {
        end = start + longestText;
        while (isInsideCharacter(text, end))
        {
            --end;
        }
    }
    found.lines.push_back({lineStart + start, number, static_cast<uint32_t>(found.text.size()),
                           static_cast<uint32_t>(found.matches.size()), isCut});
    found.text += text.substr(start, end - start);
}

FileMatches findInText(std::string_view text, buffer::Searcher& searcher, const std::atomic<bool>& cancelled,
                     size_t most)
{
    FileMatches found;
    size_t lineStart = 0;
    size_t lineEnd = 0; // of the last line that was added
    uint32_t number = 0;
    for (const buffer::TextRange& match : searcher.findAll(text, cancelled, most).matches)
    {
        if (found.lines.empty() || match.start > lineEnd)
        {
            for (size_t end = text.find('\n', lineStart); end < match.start; end = text.find('\n', lineStart))
            {
                lineStart = end + 1;
                ++number;
            }
            lineEnd = std::min(text.find('\n', match.start), text.size());

            addLine(found, text.substr(lineStart, lineEnd - lineStart), lineStart, number, match.start);
        }
        found.matches.push_back(match);
    }
    found.lines.shrink_to_fit();
    found.matches.shrink_to_fit();
    found.text.shrink_to_fit();
    return found;
}

std::optional<std::string> textToSearch(const std::filesystem::path& path)
{
    std::optional<FileStamp> stamp = fileStamp(path); // nothing if it's a pipe, say
    if (!stamp || !stamp->exists || stamp->size > largestSearched)
    {
        return std::nullopt;
    }
    Result<std::vector<std::byte>> bytes = readFile(path);
    if (!bytes)
    {
        return std::nullopt;
    }
    std::string_view raw(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    std::string converted;
    std::string_view text = buffer::decode(raw, buffer::encodingOf(raw), converted);
    return text.substr(0, binaryCheck).contains('\0') ? std::nullopt : std::optional(std::string(text));
}

SearchedFile searchFile(const std::filesystem::path& path, buffer::Searcher& searcher,
                        const std::atomic<bool>& cancelled, size_t most)
{
    std::optional<FileStamp> stamp = fileStamp(path); // nothing if it's a pipe, say
    if (!stamp || !stamp->exists || stamp->size > largestSearched)
    {
        return {.found = {}, .isMissed = true};
    }
    Result<std::vector<std::byte>> bytes = readFile(path);
    if (!bytes)
    {
        return {.found = {}, .isMissed = true};
    }
    std::string_view raw(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    std::string converted;
    std::string_view text = buffer::decode(raw, buffer::encodingOf(raw), converted);
    if (text.substr(0, binaryCheck).contains('\0'))
    {
        return {};
    }
    return {.found = findInText(text, searcher, cancelled, most)};
}

} // namespace osmium::project
