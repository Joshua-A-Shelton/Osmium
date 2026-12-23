#include "project/FileReplace.h"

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
    std::optional<std::string> text =
        change(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    if (!text || fileStamp(path) != before) // or another program was faster
    {
        return false;
    }
    std::string_view pieces[] = {*text};
    if (Result<void> written = writeFile(path, pieces); !written)
    {
        return std::unexpected(written.error());
    }
    return true;
}

} // namespace

std::optional<NewText> replaceMatches(std::string_view text, const Replacing& what, std::span<const uint64_t> offsets)
{
    std::atomic<bool> never = false;
    std::vector<buffer::TextRange> matches =
        buffer::findAll(text, what.query, never, std::numeric_limits<size_t>::max()).matches;
    if (!std::ranges::includes(matches, offsets, {}, &buffer::TextRange::start))
    {
        return std::nullopt;
    }
    size_t length = what.query.text.size();
    NewText result;
    size_t copied = 0;
    for (uint64_t offset : offsets)
    {
        result.text += text.substr(copied, offset - copied);
        result.replaced.offsets.push_back(result.text.size());
        result.replaced.originals += text.substr(offset, length);
        result.text += what.replacement;
        copied = offset + length;
    }
    result.text += text.substr(copied);
    result.replaced.newText = std::hash<std::string_view>()(result.text);
    return result;
}

std::optional<std::string> restoreMatches(std::string_view text, const Replacing& what, const Replaced& replaced)
{
    if (std::hash<std::string_view>()(text) != replaced.newText)
    {
        return std::nullopt;
    }
    size_t length = what.query.text.size();
    std::string result;
    size_t copied = 0;
    for (size_t i = 0; i < replaced.offsets.size(); ++i)
    {
        result += text.substr(copied, replaced.offsets[i] - copied);
        result += std::string_view(replaced.originals).substr(i * length, length);
        copied = replaced.offsets[i] + what.replacement.size();
    }
    result += text.substr(copied);
    return result;
}

Result<std::optional<Replaced>> replaceInFile(const std::filesystem::path& path, const Replacing& what,
                                              std::span<const uint64_t> offsets)
{
    Replaced replaced;
    Result<bool> done = rewrite(path, [&](std::string_view text) -> std::optional<std::string> {
        std::optional<NewText> changed = replaceMatches(text, what, offsets);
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

Result<bool> restoreFile(const std::filesystem::path& path, const Replacing& what, const Replaced& replaced)
{
    return rewrite(path, [&](std::string_view text) { return restoreMatches(text, what, replaced); });
}

} // namespace osmium::project
