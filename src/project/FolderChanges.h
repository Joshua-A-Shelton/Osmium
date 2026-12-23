#pragma once

// What a FolderWatcher has heard of but not reported yet. For its two
// implementations only.

#include "project/FolderWatcher.h"

#include <chrono>
#include <map>
#include <utility>

namespace osmium::project {

// How long to wait for more, after something changed.
constexpr std::chrono::milliseconds collectTime{100};

class FolderChanges
{
public:
    // `name`: of what changed in the folder, or empty if that's not known.
    void add(const std::filesystem::path& folder, const std::filesystem::path& name, bool entries)
    {
        FolderChange& change = changes[folder];
        change.folder = folder;
        change.entries |= entries;
        change.rules |= name.empty() || name == ".gitignore" || (entries && name == ".git");
    }
    std::vector<FolderChange> take()
    {
        std::vector<FolderChange> all;
        for (auto& [folder, change] : std::exchange(changes, {}))
        {
            all.push_back(change);
        }
        return all;
    }

private:
    std::map<std::filesystem::path, FolderChange> changes;
};

} // namespace osmium::project
