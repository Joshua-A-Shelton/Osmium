// The client with a server that's made for it (TestProgram.cpp): it does what
// the files' texts say, and reports what it was sent.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "lsp/Client.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

using namespace osmium;
using namespace osmium::lsp;
using namespace std::chrono_literals;

namespace {

struct Fixture
{
    std::mutex mutex;
    std::condition_variable posted;
    std::deque<std::function<void()>> tasks;

    bool ready = false;
    std::vector<PublishedDiagnostics> published;
    std::vector<std::string> messages;
    std::optional<std::string> ended;
#if defined(_WIN32)
    std::filesystem::path file = "C:\\x\\a.toy";
#else
    std::filesystem::path file = "/x/a.toy";
#endif
    std::unique_ptr<Client> client; // before the rest goes

    ~Fixture()
    {
        client.reset();
    }

    void start(std::vector<std::string> arguments = {"server"})
    {
        Result<std::unique_ptr<Client>> started =
            Client::start({OSMIUM_TEST_PROGRAM, std::move(arguments), {}}, "/x",
                          {
                              .toMainThread =
                                  [this](std::function<void()> task) {
                                      std::lock_guard lock(mutex);
                                      tasks.push_back(std::move(task));
                                      posted.notify_all();
                                  },
                              .ready = [this] { ready = true; },
                              .diagnostics = [this](PublishedDiagnostics some) { published.push_back(std::move(some)); },
                              .message = [this](Severity, std::string text) { messages.push_back(std::move(text)); },
                              .ended =
                                  [this](std::string reason) {
                                      ended = std::move(reason);
                                      client.reset(); // it may be destroyed from here
                                  },
                          });
        REQUIRE(started);
        client = std::move(*started);
    }
    // Runs what's posted, as the main loop does, until the condition holds.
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

TEST_CASE("lsp client: opens, changes and closes a file")
{
    Fixture f;
    f.start();
    REQUIRE(f.wait([&] { return f.ready; }));
    CHECK(f.client->isReady());
    CHECK(f.client->capabilities().encoding == PositionEncoding::Utf8);
    CHECK(f.client->capabilities().takesChanges);

    // It reports the whole text it has.
    f.client->opened(f.file, "toy", 1, "one\ntwo");
    REQUIRE(f.wait([&] { return f.published.size() == 1; }));
    CHECK(f.published[0].file == f.file);
    CHECK(f.published[0].version == 1);
    CHECK(f.published[0].diagnostics.at(0).message == "one\ntwo");

    std::vector<TextChange> changes = {{Range{{1, 0}, {1, 3}}, "2"}, {Range{{0, 0}, {0, 0}}, "zero\n"}};
    f.client->changed(f.file, 2, changes);
    REQUIRE(f.wait([&] { return f.published.size() == 2; }));
    CHECK(f.published[1].version == 2);
    CHECK(f.published[1].diagnostics.at(0).message == "zero\none\n2");

    f.client->closed(f.file);
    REQUIRE(f.wait([&] { return f.published.size() == 3; }));
    CHECK(f.published[2].diagnostics.empty());
}

TEST_CASE("lsp client: messages, and requests it doesn't know")
{
    Fixture f;
    f.start();
    REQUIRE(f.wait([&] { return f.ready; }));
    f.client->opened(f.file, "toy", 1, "ask"); // it asks something, and says what the answer was
    REQUIRE(f.wait([&] { return f.messages.size() == 1; }));
    CHECK(f.messages[0] == "not supported");
}

TEST_CASE("lsp client: questions, and one that's cancelled")
{
    Fixture f;
    f.start();
    REQUIRE(f.wait([&] { return f.ready; }));
    f.client->opened(f.file, "toy", 1, "one\nwait");
    std::string answers;
    auto add = [&](const Result<Json>& answer) { answers += answer ? answer->write(false) : "error"; };
    int64_t waiting = f.client->ask("textDocument/hover", f.file, {1, 0}, {}, add);
    int64_t hasty = f.client->ask("textDocument/hover", f.file, {0, 0}, {}, add);
    f.client->cancel(waiting);
    f.client->cancel(hasty); // it's answered all the same, which nobody hears of
    f.client->ask("textDocument/hover", f.file, {0, 2}, {}, add);
    REQUIRE(f.wait([&] { return !answers.empty(); }));
    CHECK(answers.contains("one"));
    CHECK(answers.find("contents") == answers.rfind("contents"));
}

TEST_CASE("lsp client: stops")
{
    Fixture f;
    f.start();
    REQUIRE(f.wait([&] { return f.ready; }));
    f.client->stop();
    CHECK_FALSE(f.client->isReady());
    REQUIRE(f.wait([&] { return f.ended.has_value(); }));
    CHECK(f.ended->empty());
}

TEST_CASE("lsp client: a crash, and output that isn't the protocol")
{
    for (std::string text : {"crash", "nonsense", "invalid"})
    {
        CAPTURE(text);
        Fixture f;
        f.start();
        REQUIRE(f.wait([&] { return f.ready; }));
        f.client->opened(f.file, "toy", 1, text);
        REQUIRE(f.wait([&] { return f.ended.has_value(); }));
        CHECK_FALSE(f.ended->empty());
        CHECK((text != "crash" || f.ended->contains("going down")));
    }
    // One that ends at once.
    Fixture f;
    f.start({"describe"});
    REQUIRE(f.wait([&] { return f.ended.has_value(); }));
    CHECK(f.ended->contains("code 7"));
}
