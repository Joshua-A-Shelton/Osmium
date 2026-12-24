// Starting programs and talking to them: the real thing, with a program made
// for it (TestProgram.cpp).

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "platform/Process.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>

using namespace osmium;
using namespace osmium::platform;
using namespace std::chrono_literals;

namespace {

struct Fixture
{
    std::mutex mutex;
    std::condition_variable changed;
    std::string output;
    std::string errors;
    std::optional<int> code;

    Process::Host host()
    {
        auto add = [this](std::string Fixture::* to) {
            return [this, to](std::string_view text) {
                std::lock_guard lock(mutex);
                (this->*to) += text;
                changed.notify_all();
            };
        };
        return {add(&Fixture::output), add(&Fixture::errors), [this](int with) {
                    std::lock_guard lock(mutex);
                    code = with;
                    changed.notify_all();
                }};
    }
    template <class Condition>
    bool wait(Condition condition)
    {
        std::unique_lock lock(mutex);
        return changed.wait_for(lock, 20s, condition);
    }
    std::unique_ptr<Process> start(std::vector<std::string> arguments, std::filesystem::path folder = {})
    {
        Result<std::unique_ptr<Process>> process =
            Process::start({OSMIUM_TEST_PROGRAM, std::move(arguments), std::move(folder)}, host());
        REQUIRE(process);
        return std::move(*process);
    }
};

} // namespace

TEST_CASE("process: its input, output and end")
{
    Fixture f;
    std::unique_ptr<Process> process = f.start({"echo"});
    process->write("one ");
    process->write("two");
    CHECK(f.wait([&] { return f.output == "one two"; }));
    process->closeInput();
    CHECK(f.wait([&] { return f.code.has_value(); }));
    CHECK(f.code == 0);
    CHECK(process->waitForEnd(0ms));
    process->write("nobody is there"); // nothing happens
}

TEST_CASE("process: far more than a pipe holds, in both directions")
{
    Fixture f;
    std::unique_ptr<Process> process = f.start({"echo"});
    std::string text;
    while (text.size() < 5'000'000)
    {
        text += std::to_string(text.size()) + " ";
    }
    process->write(text); // it can't be stuck, though nobody has read any yet
    process->closeInput();
    CHECK(f.wait([&] { return f.code.has_value(); }));
    CHECK(f.output == text);
}

TEST_CASE("process: arguments, folder, error output and code")
{
    Fixture f;
    std::filesystem::path folder = std::filesystem::canonical(std::filesystem::temp_directory_path());
    std::vector<std::string> odd = {"plain", "", "two words", "quo\"te", "back\\", "both\\\"", "ünïcode"};
    std::vector<std::string> arguments = {"describe"};
    arguments.insert(arguments.end(), odd.begin(), odd.end());
    std::unique_ptr<Process> process = f.start(arguments, folder);
    CHECK(f.wait([&] { return f.code.has_value(); }));
    std::string expected;
    for (const std::string& argument : odd)
    {
        expected += "[" + argument + "]";
    }
    CHECK(f.output == expected);
    CHECK(f.errors == pathText(folder));
    CHECK(f.code == 7);
}

TEST_CASE("process: destroyed while it runs, it's ended")
{
    Fixture f;
    auto before = std::chrono::steady_clock::now();
    {
        std::unique_ptr<Process> process = f.start({"sleep"});
        process->write("x");
        CHECK_FALSE(process->waitForEnd(50ms));
    }
    CHECK(std::chrono::steady_clock::now() - before < 10s);
    CHECK_FALSE(f.code); // nothing is reported after that
}

TEST_CASE("process: a crash")
{
    Fixture f;
    std::unique_ptr<Process> process = f.start({"crash"});
    CHECK(f.wait([&] { return f.code.has_value(); }));
    CHECK(f.code != 0);
}

TEST_CASE("process: a program or folder that isn't there")
{
    Result<std::unique_ptr<Process>> process = Process::start({"osmium-has-no-such-program", {}, {}}, {});
    REQUIRE_FALSE(process);
    CHECK(process.error().code == ErrorCode::NotFound);
    process = Process::start({OSMIUM_TEST_PROGRAM, {"echo"}, "/no/such/folder"}, {});
    REQUIRE_FALSE(process);
    CHECK(process.error().code == ErrorCode::Platform);
}
