#pragma once

// What a file can be indented with, for a Picker. A row's choice is its
// indentationName().

#include "editor/Indentation.h"
#include "editor/PickerList.h"

#include <string_view>

namespace osmium::editor {

class IndentationList : public PickerList
{
public:
    explicit IndentationList(Indentation current); // which starts out selected

    std::string_view prompt() const override
    {
        return "Indent this file with";
    }
    std::string_view emptyText() const override
    {
        return "No matching indentation";
    }
    void setQuery(std::string_view query) override;

private:
    Indentation current;
};

} // namespace osmium::editor
