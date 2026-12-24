#include "editor/Notices.h"

#include <algorithm>
#include <utility>

namespace osmium::editor {

namespace {

constexpr std::chrono::seconds shownFor(8);
constexpr size_t mostNotices = 4; // at once; the oldest goes for another one

} // namespace

void Notices::add(Notice notice, Clock::time_point now)
{
    closeAbout(notice.about);
    if (notices.size() == mostNotices)
    {
        close(notices.front().number);
    }
    notice.number = ++lastNumber;
    bool stays = notice.stays || !notice.buttons.empty();
    ends.push_back(stays ? std::nullopt : std::optional(now + shownFor));
    notices.push_back(std::move(notice));
    ++changes;
}

void Notices::close(uint64_t number)
{
    auto found = std::ranges::find(notices, number, &Notice::number);
    if (found != notices.end())
    {
        ends.erase(ends.begin() + (found - notices.begin()));
        notices.erase(found);
        ++changes;
    }
}

void Notices::closeAbout(const std::string& about)
{
    auto found = std::ranges::find(notices, about, &Notice::about);
    if (!about.empty() && found != notices.end())
    {
        close(found->number);
    }
}

std::optional<Notices::Clock::time_point> Notices::dueAt() const
{
    std::optional<Clock::time_point> first;
    for (const std::optional<Clock::time_point>& end : ends)
    {
        first = end && (!first || *end < *first) ? end : first;
    }
    return first;
}

void Notices::removeOld(Clock::time_point now)
{
    for (size_t i = notices.size(); i-- > 0;)
    {
        if (ends[i] && *ends[i] <= now)
        {
            close(notices[i].number);
        }
    }
}

} // namespace osmium::editor
