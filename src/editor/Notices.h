#pragma once

// Notifications (spec §8.1): something went wrong, or changed, that no
// command was about. What there is to tell is here; NoticeView shows it.

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

struct Notice
{
    std::string about; // takes the place of an earlier one about the same thing
    std::string text;
    bool isError = false;
    // Something can be done about it: a button for each command, or for
    // something else to do. It then stays until it's closed.
    struct Button
    {
        std::string label;
        std::string command;
        std::function<void()> run = {}; // instead of a command
    };
    std::vector<Button> buttons = {};
    bool stays = false; // even without a button
    uint64_t number = 0; // given by Notices
};

class Notices
{
public:
    using Clock = std::chrono::steady_clock;

    void add(Notice notice, Clock::time_point now);
    void close(uint64_t number);
    void closeAbout(const std::string& about); // it isn't so any more
    std::span<const Notice> all() const // the latest last
    {
        return notices;
    }
    // When to call removeOld(). Nothing if none goes by itself.
    std::optional<Clock::time_point> dueAt() const;
    void removeOld(Clock::time_point now);
    uint64_t version() const // another one after each change
    {
        return changes;
    }

private:
    std::vector<Notice> notices;
    std::vector<std::optional<Clock::time_point>> ends; // for each
    uint64_t lastNumber = 0;
    uint64_t changes = 0;
};

} // namespace osmium::editor
