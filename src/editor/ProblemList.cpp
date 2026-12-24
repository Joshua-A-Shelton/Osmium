#include "editor/ProblemList.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace osmium::editor {

bool ProblemList::update()
{
    std::vector<Group> now;
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        if (!file->problems.all().empty())
        {
            now.push_back({file.get(), file->problems.version(), file->buffer.path(), {}});
        }
    }
    std::ranges::sort(now, {}, &Group::path);
    if (std::ranges::equal(now, groups, [](const Group& a, const Group& b) {
            return a.file == b.file && a.version == b.version && a.path == b.path;
        }))
    {
        return false;
    }

    // The selection stays in its file, and about where it was in there.
    std::optional<InGroup> place;
    const FileSession::File* file = nullptr;
    if (!groups.empty())
    {
        place = find(selection);
        file = groups[place->group].file; // only compared: it may be gone
    }
    groups = std::move(now);
    errors = 0;
    warnings = 0;
    for (Group& group : groups)
    {
        errors += group.file->problems.errorCount();
        warnings += group.file->problems.warningCount();
        std::span<const Problem> problems = group.file->problems.all();
        group.order.resize(problems.size());
        std::iota(group.order.begin(), group.order.end(), size_t{0});
        std::ranges::stable_partition(group.order, [&](size_t i) { return !problems[i].isHint(); });
    }
    std::erase_if(collapsed, [&](uint64_t number) { return session.find(number) == nullptr; });
    size_t start = 0;
    for (const Group& group : groups)
    {
        if (group.file == file)
        {
            selection = start + std::min(place->index, rowsOf(group) - 1);
        }
        start += rowsOf(group);
    }
    selection = std::min(selection, start > 0 ? start - 1 : 0);
    return true;
}

// --- Rows -------------------------------------------------------------------------

size_t ProblemList::rowCount() const
{
    size_t count = 0;
    for (const Group& group : groups)
    {
        count += rowsOf(group);
    }
    return count;
}

ProblemList::InGroup ProblemList::find(size_t row) const
{
    size_t group = 0;
    while (group + 1 < groups.size() && row >= rowsOf(groups[group]))
    {
        row -= rowsOf(groups[group++]);
    }
    return {group, std::min(row, rowsOf(groups[group]) - 1)};
}

ProblemList::Row ProblemList::row(size_t index) const
{
    InGroup at = find(index);
    const Group& group = groups[at.group];
    return {group.file, at.index == 0 ? nullptr : &group.file->problems.all()[group.order[at.index - 1]]};
}

size_t ProblemList::rowOfFile(size_t row) const
{
    return groups.empty() ? 0 : row - find(row).index;
}

void ProblemList::select(size_t row)
{
    size_t count = rowCount();
    selection = count > 0 ? std::min(row, count - 1) : 0;
}

void ProblemList::moveSelection(long rows)
{
    select(static_cast<size_t>(std::max(0L, static_cast<long>(selection) + rows)));
}

bool ProblemList::isCollapsed(const FileSession::File& file) const
{
    return std::ranges::contains(collapsed, file.number);
}

void ProblemList::toggle(size_t row)
{
    if (groups.empty())
    {
        return;
    }
    select(rowOfFile(row));
    uint64_t number = groups[find(row).group].file->number;
    if (std::erase(collapsed, number) == 0)
    {
        collapsed.push_back(number);
    }
}

// --- Going through them -----------------------------------------------------------

std::optional<ProblemList::Place> ProblemList::next(std::optional<Place> from, bool forward) const
{
    const FileSession::File* file = from ? session.find(from->file) : nullptr;
    if (file)
    {
        if (const Problem* problem = file->problems.next(from->offset, forward))
        {
            return Place{file->number, problem->range.start};
        }
    }
    // The other files, starting after this one, and last this one again.
    std::vector<const FileSession::File*> files;
    for (const Group& group : groups)
    {
        if (group.file->problems.errorCount() + group.file->problems.warningCount() > 0)
        {
            files.push_back(group.file);
        }
    }
    if (!forward)
    {
        std::ranges::reverse(files);
    }
    if (files.empty())
    {
        return std::nullopt;
    }
    auto isAfter = [&](const FileSession::File* other) {
        return !file || (forward ? file->buffer.path() < other->buffer.path() : other->buffer.path() < file->buffer.path());
    };
    auto found = std::ranges::find_if(files, isAfter);
    const FileSession::File& next = found != files.end() ? **found : *files.front();
    if (!forward)
    {
        return Place{next.number, next.problems.next(SIZE_MAX, false)->range.start};
    }
    std::span<const Problem> all = next.problems.all();
    return Place{next.number, std::ranges::find_if(all, [](const Problem& p) { return !p.isHint(); })->range.start};
}

} // namespace osmium::editor
