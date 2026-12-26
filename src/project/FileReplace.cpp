#include "project/FileReplace.h"

#include "buffer/Encoding.h"
#include "core/File.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <limits>

namespace osmium::project {

namespace {

// Has `change` make a new text from the file's, and writes that. False if
// there's none.
Result<bool> rewrite(const std::filesystem::path& path,
                     const std::function<std::optional<std::string>(std::string_view text)>& change)
{
    std::optional<FileStamp> before = fileStamp(path);
    Result<std::vector<std::byte>> bytes = readFile(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::string_view raw(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    buffer::Encoding encoding = buffer::encodingOf(raw);
    std::string converted;
    std::optional<std::string> text = change(buffer::decode(raw, encoding, converted));
    if (!text || fileStamp(path) != before) // or another program was faster
    {
        return false;
    }
    std::string_view pieces[] = {*text};
    // In the encoding it was in.
    if (Result<void> written = writeFile(path, buffer::encode(pieces, encoding, converted)); !written)
    {
        return std::unexpected(written.error());
    }
    return true;
}

NewText withReplaced(std::string_view text, std::span<const buffer::TextRange> places,
                     const std::function<std::string(const buffer::TextRange& place)>& textFor)
{
    NewText result;
    size_t copied = 0;
    for (const buffer::TextRange& place : places)
    {
        std::string replacement = textFor(place);
        result.text += text.substr(copied, place.start - copied);
        result.replaced.places.push_back({result.text.size(), replacement.size(), place.end - place.start});
        result.replaced.originals += text.substr(place.start, place.end - place.start);
        result.text += replacement;
        copied = place.end;
    }
    result.text += text.substr(copied);
    result.replaced.newText = std::hash<std::string_view>()(result.text);
    return result;
}

} // namespace

std::optional<NewText> replaceMatches(std::string_view text, const Replacing& what,
                                      std::span<const buffer::TextRange> matches)
{
    std::atomic<bool> never = false;
    std::vector<buffer::TextRange> all =
        buffer::findAll(text, what.query, never, std::numeric_limits<size_t>::max()).matches;
    auto isBefore = [](const buffer::TextRange& a, const buffer::TextRange& b) {
        return a.start != b.start ? a.start < b.start : a.end < b.end;
    };
    if (!std::ranges::includes(all, matches, isBefore))
    {
        return std::nullopt;
    }
    size_t lineFeed = text.find('\n');
    bool hasCarriageReturns = lineFeed != std::string_view::npos && lineFeed > 0 && text[lineFeed - 1] == '\r';
    buffer::Replacer replacer(what.query, what.replacement, hasCarriageReturns ? "\r\n" : "\n");
    return withReplaced(text, matches, [&](const buffer::TextRange& match) { return replacer.textFor(text, match); });
}

std::optional<NewText> replaceName(std::string_view text, std::string_view oldName, std::string_view newName,
                                   std::span<const buffer::TextRange> places)
{
    bool areThere = std::ranges::all_of(places, [&](const buffer::TextRange& place) {
        return place.end <= text.size() && place.start <= place.end &&
               text.substr(place.start, place.end - place.start) == oldName;
    });
    if (!areThere)
    {
        return std::nullopt;
    }
    return withReplaced(text, places, [&](const buffer::TextRange&) { return std::string(newName); });
}

std::optional<std::string> restoreMatches(std::string_view text, const Replaced& replaced)
{
    if (std::hash<std::string_view>()(text) != replaced.newText)
    {
        return std::nullopt;
    }
    std::string result;
    size_t copied = 0;
    std::string_view originals = replaced.originals;
    for (const Replaced::Place& place : replaced.places)
    {
        result += text.substr(copied, place.offset - copied);
        result += originals.substr(0, place.oldLength);
        originals.remove_prefix(place.oldLength);
        copied = place.offset + place.newLength;
    }
    result += text.substr(copied);
    return result;
}

Result<std::optional<Replaced>> changeFile(const std::filesystem::path& path,
                                           const std::function<std::optional<NewText>(std::string_view text)>& change)
{
    Replaced replaced;
    Result<bool> done = rewrite(path, [&](std::string_view text) -> std::optional<std::string> {
        std::optional<NewText> changed = change(text);
        if (!changed)
        {
            return std::nullopt;
        }
        replaced = std::move(changed->replaced);
        return std::move(changed->text);
    });
    if (!done)
    {
        return std::unexpected(done.error());
    }
    return *done ? std::optional(std::move(replaced)) : std::nullopt;
}

Result<bool> canChange(const std::filesystem::path& path, const std::function<bool(std::string_view text)>& isRight)
{
    Result<std::vector<std::byte>> bytes = readFile(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    std::string_view raw(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    std::string converted;
    return isRight(buffer::decode(raw, buffer::encodingOf(raw), converted));
}

Result<bool> restoreFile(const std::filesystem::path& path, const Replaced& replaced)
{
    return rewrite(path, [&](std::string_view text) { return restoreMatches(text, replaced); });
}

} // namespace osmium::project
