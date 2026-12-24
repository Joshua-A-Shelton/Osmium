#include "editor/FileProblems.h"

#include <algorithm>
#include <ranges>
#include <tuple>
#include <utility>

namespace osmium::editor {

FileProblems::FileProblems(Buffer& text) : buffer(text)
{
    buffer.watch(*this);
}

FileProblems::~FileProblems()
{
    buffer.unwatch(*this);
}

void FileProblems::set(std::vector<Problem> reported)
{
    if (reported.empty() && problems.empty())
    {
        return;
    }
    problems = std::move(reported);
    std::ranges::stable_sort(problems, {}, [](const Problem& p) { return std::tuple(p.range.start, p.severity); });
    count();
}

void FileProblems::count()
{
    errors = static_cast<size_t>(std::ranges::count(problems, lsp::Severity::Error, &Problem::severity));
    warnings = static_cast<size_t>(std::ranges::count(problems, lsp::Severity::Warning, &Problem::severity));
    ++changes;
}

const Problem* FileProblems::next(size_t offset, bool forward) const
{
    if (forward)
    {
        auto found = std::ranges::find_if(
            problems, [&](const Problem& p) { return !p.isHint() && p.range.start > offset; });
        return found != problems.end() ? &*found : nullptr;
    }
    // Of several at one place the first, too.
    const Problem* best = nullptr;
    for (const Problem& problem : problems)
    {
        if (!problem.isHint() && problem.range.start < offset && (!best || problem.range.start > best->range.start))
        {
            best = &problem;
        }
    }
    return best;
}

void FileProblems::replaced(size_t offset, size_t removed, size_t inserted)
{
    size_t removedEnd = offset + removed;
    // Those whose text is all gone go with it.
    size_t dropped = removed == 0 ? 0 : std::erase_if(problems, [&](const Problem& p) {
        return p.range.start >= offset && p.range.end <= removedEnd && p.range.start < p.range.end;
    });
    for (Problem& problem : problems)
    {
        auto move = [&](size_t& place, bool isEnd) {
            if (place >= removedEnd && (place > offset || !isEnd))
            {
                place = place - removed + inserted; // it's after what changed
            }
            else if (place > offset)
            {
                place = offset + (isEnd ? 0 : inserted);
            }
        };
        move(problem.range.start, false);
        move(problem.range.end, true);
        problem.range.end = std::max(problem.range.start, problem.range.end);
    }
    if (dropped > 0)
    {
        count();
    }
}

} // namespace osmium::editor
