#pragma once

// The folders that were open, in a Picker (spec §10.7): each by its name,
// with its path beside it. What's typed is looked for in the names, or if
// it isn't in one, in the whole path.

#include "editor/PickerList.h"

#include <filesystem>
#include <string_view>
#include <vector>

namespace osmium::editor {

class RecentFoldersList : public PickerList
{
public:
    // The latest first. A row's choice is the folder's pathText().
    explicit RecentFoldersList(std::vector<std::filesystem::path> folders);

    std::string_view prompt() const override
    {
        return "Type to find a recent folder";
    }
    std::string_view emptyText() const override
    {
        return "No matching folder";
    }
    void setQuery(std::string_view query) override;

private:
    std::vector<std::filesystem::path> folders;
};

} // namespace osmium::editor
