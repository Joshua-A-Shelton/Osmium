#include "editor/PickerList.h"

#include <algorithm>

namespace osmium::editor {

void PickerList::select(size_t row)
{
    if (row < rowList.size())
    {
        selectedRow = row;
    }
}

void PickerList::moveSelection(long rows)
{
    if (rowList.empty())
    {
        return;
    }
    long last = static_cast<long>(rowList.size()) - 1;
    long to = static_cast<long>(selectedRow) + rows;
    if (rows == 1 || rows == -1)
    {
        to = to < 0 ? last : to > last ? 0 : to;
    }
    selectedRow = static_cast<size_t>(std::clamp(to, 0L, last));
}

} // namespace osmium::editor
