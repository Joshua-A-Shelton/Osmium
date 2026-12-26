#pragma once

// Shared by the tests of what uses language servers: a workspace, and servers
// for its files "a" and "b", which are the server of TestProgram.cpp. Include
// doctest first.

#include "WorkspaceFixture.h"
#include "core/Json.h"
#include "editor/LanguageServers.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace osmium::editor::testing {

using namespace std::chrono_literals;

struct ServersFixture
{
    Fixture f;
    std::filesystem::path languagesFolder = std::filesystem::temp_directory_path() / "osmium-servers-test";
    Languages languages;
    std::mutex mutex;
    std::condition_variable posted;
    std::deque<std::function<void()>> tasks;
    LanguageServers::Clock::time_point now{1000h};
    std::vector<Notice> notices;
    std::string withdrawn;
    std::string told;
    int indexed = 0;
    LanguageServers servers{
        {
            .toMainThread =
                [this](std::function<void()> task) {
                    std::lock_guard lock(mutex);
                    tasks.push_back(std::move(task));
                    posted.notify_all();
                },
            .runInBackground = [this](FileSession::Job job) { f.jobs.push_back(std::move(job)); },
            .now = [this] { return now; },
            .changed = [] {},
            .watch = [] {},
            .tell = [this](const std::string& message) { told += message; },
            .notify = [this](Notice notice) { notices.push_back(std::move(notice)); },
            .withdraw = [this](const std::string& about) { withdrawn += about; },
            .indexed = [this] { ++indexed; },
        },
        f.session, languages};

    explicit ServersFixture(const std::string& program = OSMIUM_TEST_PROGRAM, const std::string& argument = "server")
    {
        std::filesystem::remove_all(languagesFolder);
        std::filesystem::create_directories(languagesFolder);
        setServer(R"({ "command": )" + Json(program).write(false) + R"(, "args": [")" + argument + "\"] }");
    }
    ~ServersFixture()
    {
        std::filesystem::remove_all(languagesFolder);
    }
    void setServer(const std::string& server)
    {
        std::ofstream(languagesFolder / "toy.json")
            << R"({ "files": ["a", "b"], "server": )" << server << R"(, "states": { "main": [] } })";
        REQUIRE(languages.load(languagesFolder).empty());
    }
    const FileSession::File* file(const char* name)
    {
        for (const auto& open : f.session.files())
        {
            if (open->buffer.path().filename() == name)
            {
                return open.get();
            }
        }
        return nullptr;
    }
    // The message reported for the file, or "none".
    std::string problem(const char* name)
    {
        const FileSession::File* open = file(name);
        return open && open->problems.all().size() == 1 ? open->problems.all()[0].message : "none";
    }
    template <class Condition>
    bool wait(Condition condition)
    {
        auto end = std::chrono::steady_clock::now() + 20s;
        while (!condition())
        {
            std::unique_lock lock(mutex);
            if (!posted.wait_until(lock, end, [this] { return !tasks.empty(); }))
            {
                return false;
            }
            std::function<void()> task = std::move(tasks.front());
            tasks.pop_front();
            lock.unlock();
            task();
        }
        return true;
    }
};

} // namespace osmium::editor::testing
