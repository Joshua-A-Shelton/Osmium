#pragma once

// Pieces of an open file's text that stay on the same text while it's edited
// (spec §8.1): the places where a name is used. One that's replaced as a whole
// becomes what's there instead; one whose text is deleted is empty from then
// on.

#include "editor/Buffer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace osmium::editor {

// An edit, as a TextWatcher hears of it.
struct ReplacedText
{
    size_t offset;
    size_t removed;
    size_t inserted;
};

// Where the range is after an edit elsewhere, or in it.
constexpr TextRange rangeAfter(TextRange range, size_t offset, size_t removed, size_t inserted)
{
    size_t end = offset + removed;
    if (range.start == range.end || offset >= range.end)
    {
        return range;
    }
    if (end <= range.start)
    {
        return {range.start - removed + inserted, range.end - removed + inserted};
    }
    if (offset <= range.start && end >= range.end)
    {
        bool isJustThat = offset == range.start && end == range.end;
        return {offset, isJustThat ? offset + inserted : offset};
    }
    if (offset < range.start)
    {
        return {offset + inserted, range.end - removed + inserted};
    }
    return {range.start, end > range.end ? offset : range.end - removed + inserted};
}

class TextRanges : private TextWatcher
{
public:
    explicit TextRanges(Buffer& itsBuffer) : buffer(itsBuffer) // which must outlive it
    {
        buffer.watch(*this);
    }
    ~TextRanges() override
    {
        buffer.unwatch(*this);
    }
    TextRanges(const TextRanges&) = delete;
    TextRanges& operator=(const TextRanges&) = delete;

    void set(std::vector<TextRange> places)
    {
        ranges = std::move(places);
        ++changes;
    }
    const std::vector<TextRange>& all() const // as many as were set
    {
        return ranges;
    }
    uint64_t version() const // another one after each edit, too
    {
        return changes;
    }

    // From now on, remembers the edits, for ranges that are still to be set.
    void keepEdits()
    {
        edits.emplace();
    }
    TextRange afterEdits(TextRange range) const
    {
        for (size_t i = 0; edits && i < edits->size(); ++i)
        {
            range = rangeAfter(range, (*edits)[i].offset, (*edits)[i].removed, (*edits)[i].inserted);
        }
        return range;
    }
    void forgetEdits()
    {
        edits.reset();
    }

private:
    void replaced(size_t offset, size_t removed, size_t inserted) override
    {
        for (TextRange& range : ranges)
        {
            range = rangeAfter(range, offset, removed, inserted);
        }
        if (edits)
        {
            edits->push_back({offset, removed, inserted});
        }
        ++changes;
    }

    Buffer& buffer;
    std::vector<TextRange> ranges;
    std::optional<std::vector<ReplacedText>> edits;
    uint64_t changes = 0;
};

} // namespace osmium::editor
