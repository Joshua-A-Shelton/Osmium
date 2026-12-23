#pragma once

// What a Picker shows: rows filtered by what's typed, the best first, and
// which one is selected. The command palette and quick open each have their
// own kind. GPU-free, so they're unit tested.

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace osmium::editor {

struct PickerRow
{
    std::string choice; // what's handed on if it's chosen: a command's name, say
    std::string title;
    std::vector<size_t> titleMatches; // the bytes of it that matched what's typed
    std::string detail;               // dimmed, after the title
    std::vector<size_t> detailMatches;
    std::string keys; // at the right end: a command's shortcut
};

class PickerList
{
public:
    virtual ~PickerList() = default;

    virtual std::string_view prompt() const = 0;    // in the empty field
    virtual std::string_view emptyText() const = 0; // instead of rows, if there are none

    // Filters by what's typed, and selects the best match.
    virtual void setQuery(std::string_view query) = 0;
    // False while the rows for the query are still being worked out; until
    // then there are the ones from before.
    virtual bool isReady() const
    {
        return true;
    }
    // Called when the rows changed, or isReady(), other than by a call here.
    void setOnChanged(std::function<void()> callback)
    {
        onChanged = std::move(callback);
    }

    std::span<const PickerRow> rows() const
    {
        return rowList;
    }
    // The selected row. Meaningless if there are no rows.
    size_t selected() const
    {
        return selectedRow;
    }
    void select(size_t row);
    // One row up or down goes on at the other end; a page stops there.
    void moveSelection(long rows);

protected:
    void setRows(std::vector<PickerRow> rows) // and selects the first
    {
        rowList = std::move(rows);
        selectedRow = 0;
    }
    void changed()
    {
        if (onChanged)
        {
            onChanged();
        }
    }

private:
    std::vector<PickerRow> rowList;
    size_t selectedRow = 0;
    std::function<void()> onChanged;
};

} // namespace osmium::editor
