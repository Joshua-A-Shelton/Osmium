#pragma once

// Places in an open file that stay on the same text while it's edited, for as
// long as someone keeps them (spec §8.1: going back). Once the file is
// closed, they stay what they were last.

#include "editor/Buffer.h"

#include <cstddef>
#include <memory>
#include <vector>

namespace osmium::editor {

using PlaceMark = std::shared_ptr<const size_t>; // the offset

class PlaceMarks : private TextWatcher
{
public:
    explicit PlaceMarks(Buffer& itsBuffer) : buffer(itsBuffer) // which must outlive it
    {
        buffer.watch(*this);
    }
    ~PlaceMarks() override
    {
        buffer.unwatch(*this);
    }
    PlaceMarks(const PlaceMarks&) = delete;
    PlaceMarks& operator=(const PlaceMarks&) = delete;

    PlaceMark mark(size_t offset)
    {
        std::erase_if(marks, [](const std::weak_ptr<size_t>& mark) { return mark.expired(); });
        auto added = std::make_shared<size_t>(offset);
        marks.push_back(added);
        return added;
    }

private:
    void replaced(size_t offset, size_t removed, size_t inserted) override
    {
        for (const std::weak_ptr<size_t>& each : marks)
        {
            std::shared_ptr<size_t> mark = each.lock();
            if (mark && *mark > offset)
            {
                *mark = *mark >= offset + removed ? *mark - removed + inserted : offset;
            }
        }
    }

    Buffer& buffer;
    std::vector<std::weak_ptr<size_t>> marks;
};

} // namespace osmium::editor
