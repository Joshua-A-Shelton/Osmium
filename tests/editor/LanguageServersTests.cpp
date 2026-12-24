// The servers' lifecycle, with the server of TestProgram.cpp: for each file
// it reports the text it has of it, as an error.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"
#include "core/Json.h"
#include "editor/LanguageServers.h"

#include <condition_variable>
#include <mutex>
#include <string>

using namespace osmium;
using namespace osmium::editor;
using namespace std::chrono_literals;

namespace {

struct Setup
{
    testing::Fixture f;
    std::filesystem::path languagesFolder = std::filesystem::temp_directory_path() / "osmium-servers-test";
    Languages languages;
    std::mutex mutex;
    std::condition_variable posted;
    std::deque<std::function<void()>> tasks;
    LanguageServers::Clock::time_point now{1000h};
    std::vector<Notice> notices;
    std::string withdrawn;
    std::string told;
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
        },
        f.session, languages};

    explicit Setup(const std::string& program = OSMIUM_TEST_PROGRAM, const std::string& argument = "server")
    {
        std::filesystem::remove_all(languagesFolder);
        std::filesystem::create_directories(languagesFolder);
        setServer(R"({ "command": )" + Json(program).write(false) + R"(, "args": [")" + argument + "\"] }");
    }
    ~Setup()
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

} // namespace

TEST_CASE("servers: started with the first file, and told about edits")
{
    Setup s;
    s.f.load("c");
    s.servers.update();
    CHECK_FALSE(s.file("c")->serverText.server()); // no language, no server
    s.f.load("a");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") == "A"; }));
    CHECK(s.file("a")->problems.errorCount() == 1);
    s.f.type("x");
    s.f.type("y");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") == "xyA"; }));
    s.f.load("b");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("b") == "B"; }));
    CHECK(s.file("b")->serverText.server() == s.file("a")->serverText.server()); // the same one

    // What's about an older text isn't used.
    s.f.type("1");
    s.servers.update();
    s.f.type("2");
    size_t handled = 0;
    s.wait([&] { return ++handled > 1; }); // the answer to "1"
    CHECK(s.problem("b") == "B");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("b") == "12B"; }));
    CHECK(s.notices.empty());

    // Off, and on again.
    s.servers.setEnabled(false);
    CHECK(s.problem("a") == "none");
    CHECK(s.problem("b") == "none");
    s.servers.setEnabled(true);
    REQUIRE(s.wait([&] { return s.problem("a") == "xyA" && s.problem("b") == "12B"; }));
    // Another folder has other servers.
    uint64_t before = s.file("a")->serverText.server();
    s.servers.setFolder(s.f.folder);
    s.servers.update();
    REQUIRE(s.wait([&] { return s.file("a")->serverText.server() > before; }));
    // None, says the language now.
    s.setServer("null");
    s.servers.update();
    CHECK(s.problem("a") == "none");
}

TEST_CASE("servers: a crash")
{
    Setup s;
    std::ofstream(s.f.file("b"), std::ios::binary) << "crash";
    s.f.load("a");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") == "A"; }));
    s.f.load("b");
    for (std::chrono::seconds delay : {1s, 2s, 4s})
    {
        s.servers.update();
        REQUIRE(s.wait([&] { return s.servers.dueAt().has_value(); }));
        CHECK(*s.servers.dueAt() == s.now + delay);
        CHECK(s.problem("a") == "A"); // meanwhile
        CHECK(s.notices.empty());
        s.servers.update(); // not before it's time
        s.now += delay;
        s.servers.runDue();
        CHECK_FALSE(s.servers.dueAt());
    }
    REQUIRE(s.wait([&] { return !s.notices.empty(); }));
    CHECK(s.notices[0].text.contains("crashed 4 times"));
    REQUIRE(s.notices[0].buttons.size() == 1);
    CHECK(s.notices[0].buttons[0].command == "servers.restart");
    CHECK(s.problem("a") == "none");
    s.servers.update();
    CHECK_FALSE(s.servers.dueAt());

    // The user has it started again, without what made it crash.
    s.f.workspace.closeTab(s.f.workspace.activeTab()->number);
    s.servers.restart();
    REQUIRE(s.wait([&] { return s.problem("a") == "A"; }));
    CHECK(s.withdrawn.contains("server of toy"));
}

TEST_CASE("servers: a long time without a crash is a new start")
{
    Setup s;
    std::ofstream(s.f.file("b"), std::ios::binary) << "crash";
    s.f.load("b");
    for (int i = 0; i < 6; ++i)
    {
        s.servers.update();
        REQUIRE(s.wait([&] { return s.servers.dueAt().has_value(); }));
        CHECK(*s.servers.dueAt() == s.now + 1s);
        s.now += 11min;
        s.servers.runDue();
    }
    CHECK(s.notices.empty());
}

TEST_CASE("servers: a program that isn't there")
{
    Setup s("osmium-there-is-no-such-program");
    s.f.load("ab");
    s.servers.update();
    s.servers.update();
    REQUIRE(s.notices.size() == 1); // told once
    CHECK(s.notices[0].text.contains("osmium-there-is-no-such-program wasn't found"));
    CHECK_FALSE(s.servers.dueAt());
}

TEST_CASE("servers: a file that's too large isn't sent")
{
    Setup s;
    std::ofstream(s.f.file("a"), std::ios::binary) << std::string(5 * 1024 * 1024 + 1, 'x');
    s.f.load("a");
    s.servers.update();
    CHECK(s.told.contains("a is too large"));
    s.told.clear();
    s.servers.update();
    CHECK(s.told.empty());
    CHECK_FALSE(s.file("a")->serverText.server());
}

TEST_CASE("languages: one of the user's without a server has the built-in one's")
{
    Setup s;
    Languages& languages = s.languages;
    REQUIRE(languages.languageFor("x.cpp")->server);
    CHECK(languages.languageFor("x.cpp")->server->program == "clangd");
    CHECK_FALSE(languages.languageFor("x.json")->server);
    std::ofstream(s.languagesFolder / "cpp.json") << R"({ "files": ["*.cpp"], "states": { "main": [] } })";
    CHECK(languages.load(s.languagesFolder).empty());
    CHECK(languages.languageFor("x.cpp")->server->program == "clangd");
    std::ofstream(s.languagesFolder / "cpp.json") << R"({ "files": ["*.cpp"], "server": null, "states": { "main": [] } })";
    CHECK(languages.load(s.languagesFolder).empty());
    CHECK_FALSE(languages.languageFor("x.cpp")->server);
    std::ofstream(s.languagesFolder / "cpp.json")
        << R"({ "files": ["*.cpp"], "server": { "args": [1] }, "states": { "main": [] } })";
    CHECK(languages.load(s.languagesFolder).size() == 1);
}
