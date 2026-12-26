#pragma once

// Where a name is defined or implemented, if that's at several places, for a Picker: each
// with its file's name, and the line. A row's choice is its number among them.

#include "editor/PickerList.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

class DefinitionList : public PickerList
{
public:
    struct Entry
    {
        std::filesystem::path file;
        size_t line; // from 0
        std::string text; // that line
    };
    enum class Of
    {
        Definitions,
        Implementations,
    };
    explicit DefinitionList(std::vector<Entry> entries, Of what = Of::Definitions);

    std::string_view prompt() const override
    {
        return what == Of::Definitions ? "Type to find a definition" : "Type to find an implementation";
    }
    std::string_view emptyText() const override
    {
        return what == Of::Definitions ? "No matching definition" : "No matching implementation";
    }
    void setQuery(std::string_view query) override;

private:
    std::vector<Entry> entries;
    Of what;
};

} // namespace osmium::editor
