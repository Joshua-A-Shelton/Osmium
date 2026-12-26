#include "editor/ResultList.h"

#include <algorithm>
#include <span>
#include <utility>

namespace osmium::editor {

void ResultList::rowsChanged()
{
    rowStarts.clear();
    changed();
}

const std::vector<size_t>& ResultList::firstRows() const
{
    if (rowStarts.empty())
    {
        size_t rows = 0;
        for (const project::FileMatches& file : found())
        {
            rowStarts.push_back(rows);
            rows += 1 + (isCollapsed(file) ? 0 : file.lines.size());
        }
        rowStarts.push_back(rows);
    }
    return rowStarts;
}

size_t ResultList::rowCount() const
{
    return firstRows().back();
}

ResultList::Row ResultList::row(size_t index) const
{
    const std::vector<size_t>& starts = firstRows();
    size_t file = static_cast<size_t>(std::ranges::upper_bound(starts, index) - starts.begin()) - 1;
    size_t below = index - starts[file];
    return {&found()[file], below > 0 ? std::optional(below - 1) : std::nullopt};
}

ResultList::Place ResultList::placeOf(size_t index) const
{
    Row at = row(index);
    return {at.file->index, at.line ? std::optional(at.file->lines[*at.line].number) : std::nullopt};
}

// If it's gone, the next one.
size_t ResultList::rowOf(const Place& place) const
{
    auto file = std::ranges::lower_bound(found(), place.file, {}, &project::FileMatches::index);
    size_t start = firstRows()[static_cast<size_t>(file - found().begin())];
    if (file != found().end() && file->index == place.file && place.line && !isCollapsed(*file))
    {
        auto line = std::ranges::lower_bound(file->lines, *place.line, {}, &project::FoundLine::number);
        start += 1 + static_cast<size_t>(line - file->lines.begin());
    }
    return std::min(start, rowCount() - std::min<size_t>(rowCount(), 1));
}

size_t ResultList::selected() const
{
    return rowOf(selection);
}

void ResultList::select(size_t index)
{
    if (index < rowCount())
    {
        selection = placeOf(index);
        changed();
    }
}

void ResultList::moveSelection(long rows)
{
    long last = static_cast<long>(rowCount()) - 1;
    select(static_cast<size_t>(std::clamp(static_cast<long>(selected()) + rows, 0L, std::max(last, 0L))));
}

bool ResultList::isCollapsed(const project::FileMatches& file) const
{
    return std::ranges::binary_search(collapsed, file.index);
}

void ResultList::toggle(size_t index)
{
    size_t file = row(index).file->index;
    auto at = std::ranges::lower_bound(collapsed, file);
    at != collapsed.end() && *at == file ? collapsed.erase(at) : collapsed.insert(at, file);
    rowsChanged();
}

void ResultList::renumber(const std::function<size_t(size_t)>& indexOf)
{
    selection.file = indexOf(selection.file);
    std::ranges::transform(collapsed, collapsed.begin(), indexOf);
    std::ranges::sort(collapsed);
}

void ResultList::removeSelected()
{
    if (rowCount() == 0)
    {
        return;
    }
    selection = placeOf(selected());
    leaveOut(row(selected()));
}

bool ResultList::selectNextLine(bool forward)
{
    size_t rows = rowCount();
    size_t at = rows > 0 ? selected() : 0;
    for (size_t step = 0; step < rows; ++step)
    {
        at = (at + (forward ? 1 : rows - 1)) % rows;
        if (row(at).line)
        {
            select(at);
            return true;
        }
    }
    // The one there is may be selected already.
    return rows > 0 && row(selected()).line;
}

project::FileMatches withoutLine(const project::FileMatches& file, size_t without)
{
    project::FileMatches kept;
    kept.index = file.index;
    for (size_t i = 0; i < file.lines.size(); ++i)
    {
        if (i != without)
        {
            project::FoundLine line = file.lines[i];
            line.textStart = static_cast<uint32_t>(kept.text.size());
            line.firstMatch = static_cast<uint32_t>(kept.matches.size());
            kept.lines.push_back(line);
            kept.text += file.textOf(i);
            std::span<const buffer::TextRange> matches = file.matchesOf(i);
            kept.matches.insert(kept.matches.end(), matches.begin(), matches.end());
        }
    }
    return kept;
}

} // namespace osmium::editor
