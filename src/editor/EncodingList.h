#pragma once

// The encodings a file can be saved in, for a Picker. A row's choice is the
// encoding's name.

#include "buffer/Encoding.h"
#include "editor/PickerList.h"

#include <string_view>

namespace osmium::editor {

class EncodingList : public PickerList
{
public:
    explicit EncodingList(buffer::Encoding current); // which starts out selected

    std::string_view prompt() const override
    {
        return "Encoding to save the file in";
    }
    std::string_view emptyText() const override
    {
        return "No matching encoding";
    }
    void setQuery(std::string_view query) override;

private:
    buffer::Encoding current;
};

} // namespace osmium::editor
