#pragma once

// All files in a folder and the folders below it (spec §10.6), for quick
// open: listing them, and finding the ones that fit what's typed. Both are
// for a worker, as there may be hundreds of thousands.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::project {

// Paths as text (UTF-8, with "/" on every system), relative to the folder.
// They're in one long string, which takes less memory than one for each.
class FileList
{
public:
    void add(std::string_view path)
    {
        text += path;
        ends.push_back(static_cast<uint32_t>(text.size()));
    }
    size_t size() const
    {
        return ends.size();
    }
    std::string_view operator[](size_t index) const
    {
        size_t start = index == 0 ? 0 : ends[index - 1];
        return std::string_view(text).substr(start, ends[index] - start);
    }
    // There were more, but it had enough: see mostFiles.
    bool isCut = false;

private:
    std::string text;
    std::vector<uint32_t> ends; // where each one ends
};

// Someone may open their whole drive.
constexpr size_t mostFiles = 1'000'000;

// Lists a folder's files, in the order the file tree shows them, without
// what git ignores. Links to folders aren't followed, as they may lead round
// in a circle. Folders that can't be read are left out. Stops early, with
// what it has, once `cancelled` is set.
FileList listFiles(const std::filesystem::path& folder, const std::filesystem::path& userIgnoreFile,
                   const std::atomic<bool>& cancelled, size_t most = mostFiles);

// A path as it is in a FileList, if it's in that folder; else the whole path.
// `folder` may be empty.
std::string listedPath(const std::filesystem::path& path, const std::filesystem::path& folder);

// Whether the file tree has the first of two listed paths before the other.
bool isListedBefore(std::string_view a, std::string_view b);

struct FoundFile
{
    std::string path;              // as listed
    std::vector<size_t> positions; // the bytes of it that matched what's typed
};

// The files that fit `query` (see core/Fuzzy.h), the best first, `most` at
// the most. If it fits a file's name, that's better than if it takes the
// folders too. Among equally good ones the `recent` files come first (the
// latest first), then those with less around the match.
//
// With nothing typed, it's the recent files and then the others in their
// order. Recent files needn't be in the list, as long as they exist: they
// may be ignored, or in another folder (with their whole path).
std::vector<FoundFile> findFiles(const FileList& files, const std::filesystem::path& folder,
                                 std::span<const std::string> recent, std::string_view query, size_t most);

} // namespace osmium::project
