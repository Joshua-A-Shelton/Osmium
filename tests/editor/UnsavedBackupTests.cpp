// Copies of unsaved text, and finding them after a crash.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"
#include "editor/UnsavedBackup.h"

#include <chrono>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace osmium;
using namespace osmium::editor;
using osmium::editor::testing::Fixture;
using namespace std::chrono_literals;

namespace {

struct BackupFixture : Fixture
{
    std::filesystem::path all = folder / "unsaved";
    UnsavedBackup::Clock::time_point now{1h};
    std::deque<UnsavedBackup::Job> writing;
    std::string problem;
    std::unique_ptr<UnsavedBackup> backup = make();

    std::unique_ptr<UnsavedBackup> make()
    {
        return std::make_unique<UnsavedBackup>(
            UnsavedBackup::Host{[this](UnsavedBackup::Job job) { writing.push_back(std::move(job)); },
                                [this](const std::string& message) { problem = message; }},
            all);
    }
    // As the main loop does, `time` later. Whether anything was written.
    bool pass(UnsavedBackup::Clock::duration time)
    {
        backup->update(session.files(), now);
        now += time;
        std::optional<UnsavedBackup::Clock::time_point> due = backup->dueAt();
        if (due && *due <= now)
        {
            backup->writeDue(session.files(), now);
        }
        bool wrote = !writing.empty();
        while (!writing.empty())
        {
            writing.front()()();
            writing.pop_front();
        }
        return wrote;
    }
    // What's found by the next Osmium: "name=text ...".
    std::string found()
    {
        std::string out;
        for (const UnsavedBackup::Leftover& leftover : UnsavedBackup::findLeftovers(all))
        {
            for (const UnsavedBackup::Copy& copy : leftover.copies)
            {
                Result<FileSession::UnsavedText> text = UnsavedBackup::read(copy.path);
                out += copy.file.filename().string() + "=" + (text ? text->text : "?") + " ";
            }
        }
        return out;
    }
};

} // namespace

TEST_CASE("backup: written once typing stops, found after a crash")
{
    BackupFixture f;
    f.load("a");
    f.backup->setProject(f.folder);
    CHECK(!f.pass(10s));
    CHECK(!std::filesystem::exists(f.all)); // nothing until it's needed
    f.type("one\n");
    CHECK(!f.pass(500ms));
    f.type("two");
    CHECK(!f.pass(900ms));
    CHECK(f.pass(200ms));
    CHECK(!f.pass(10s)); // it's up to date
    CHECK(f.found().empty()); // this one is still running
    f.backup.reset(); // without discardAtEnd()
    std::vector<UnsavedBackup::Leftover> leftovers = UnsavedBackup::findLeftovers(f.all);
    REQUIRE(leftovers.size() == 1);
    CHECK(leftovers[0].project == f.folder);
    REQUIRE(leftovers[0].copies.size() == 1);
    CHECK(leftovers[0].copies[0].file == f.file("a"));
    Result<FileSession::UnsavedText> text = UnsavedBackup::read(leftovers[0].copies[0].path);
    REQUIRE(text);
    CHECK(text->text == "one\ntwoA");
    CHECK(text->diskHash == hashOf(buffer::Rope("A")));
    CHECK(f.found().empty()); // as long as these are held
    leftovers.clear();
    CHECK(f.found() == "a=one\ntwoA ");
}

TEST_CASE("backup: typing without a pause is backed up too")
{
    BackupFixture f;
    f.load("a");
    int written = 0;
    for (int i = 0; i < 25; ++i)
    {
        f.type("x");
        written += f.pass(900ms) ? 1 : 0;
    }
    CHECK(written == 2);
}

TEST_CASE("backup: saving, closing and quitting leave nothing behind")
{
    BackupFixture f;
    f.load("ab");
    f.type("1");
    f.workspace.activate(f.tab(0));
    f.type("2");
    CHECK(f.pass(2s));
    SUBCASE("saved")
    {
        f.save();
        f.runAll();
        CHECK(f.pass(0s)); // at once
        f.backup.reset();
        CHECK(f.found() == "b=1B ");
    }
    SUBCASE("closed without saving")
    {
        f.answers = {UnsavedChoice::Discard};
        f.workspace.closeTab(f.tab(0));
        CHECK(f.pass(0s));
        f.backup.reset();
        CHECK(f.found() == "b=1B ");
    }
    SUBCASE("quit")
    {
        f.backup->discardAtEnd();
        f.backup.reset();
        CHECK(f.found().empty());
        CHECK(std::filesystem::is_empty(f.all));
    }
}

TEST_CASE("backup: what's restored is kept until there's a new copy")
{
    BackupFixture f;
    f.load("a");
    f.type("1");
    f.pass(2s);
    f.backup.reset();
    f.backup = f.make();
    f.type("2"); // as if it had been restored
    std::vector<UnsavedBackup::Leftover> leftovers = UnsavedBackup::findLeftovers(f.all);
    REQUIRE(leftovers.size() == 1);
    std::filesystem::path old = leftovers[0].copies[0].path;
    f.backup->update(f.session.files(), f.now);
    f.backup->replaces(std::move(leftovers[0]));
    CHECK(!f.pass(500ms));
    CHECK(std::filesystem::exists(old));
    CHECK(f.pass(600ms));
    CHECK(std::filesystem::exists(old));
    f.pass(0s);
    CHECK(!std::filesystem::exists(old));
    f.backup.reset();
    CHECK(f.found() == "a=12A ");
}

TEST_CASE("backup: without a place to write, it says so once and keeps the old copies")
{
    BackupFixture f;
    f.load("a");
    f.type("1");
    f.pass(2s);
    f.backup.reset();
    std::vector<UnsavedBackup::Leftover> leftovers = UnsavedBackup::findLeftovers(f.all);
    REQUIRE(leftovers.size() == 1);
    std::filesystem::path old = leftovers[0].copies[0].path;
    f.all = f.file("b") / "not-a-folder";
    f.backup = f.make();
    f.backup->update(f.session.files(), f.now);
    f.backup->replaces(std::move(leftovers[0]));
    f.pass(2s);
    CHECK(!f.problem.empty());
    f.problem.clear();
    CHECK(!f.pass(2s));
    CHECK(f.backup->dueAt() == std::nullopt); // no busy loop
    f.type("2");
    f.pass(2s);
    CHECK(f.problem.empty());
    CHECK(std::filesystem::exists(old));
}

TEST_CASE("backup: a project's own, and of two with the same file only the later one")
{
    BackupFixture f;
    f.load("a");
    auto crash = [&](const char* typed, const std::filesystem::path& project) {
        f.type(typed);
        f.backup->setProject(project);
        f.pass(2s);
        f.backup.reset();
        f.backup = f.make();
    };
    crash("1", f.folder);
    crash("2", f.folder);
    crash("3", {});
    std::vector<UnsavedBackup::Leftover> all = UnsavedBackup::findLeftovers(f.all);
    REQUIRE(all.size() == 3);
    for (UnsavedBackup::Leftover& leftover : all)
    {
        std::string text = UnsavedBackup::read(leftover.copies[0].path)->text;
        leftover.written = std::filesystem::file_time_type(std::chrono::seconds(text.size())); // the clock may be too coarse
    }
    std::vector<UnsavedBackup::Leftover> ours = UnsavedBackup::ofProject(std::move(all), f.folder);
    REQUIRE(ours.size() == 1);
    CHECK(UnsavedBackup::read(ours[0].copies[0].path)->text == "12A");
    UnsavedBackup::remove(std::move(ours[0]));
    CHECK(UnsavedBackup::findLeftovers(f.all).size() == 2);
}

TEST_CASE("backup: the encoding to save in is kept, too")
{
    using osmium::buffer::Encoding;
    BackupFixture f;
    f.load("a");
    f.session.changeEncoding(f.workspace.activeTab()->view()->file.number, Encoding::Utf16Be);
    f.runAll();
    CHECK(f.pass(2s)); // it's all that has changed
    f.backup.reset();
    std::vector<UnsavedBackup::Leftover> leftovers = UnsavedBackup::findLeftovers(f.all);
    REQUIRE(leftovers.size() == 1);
    std::filesystem::path copy = leftovers[0].copies[0].path;
    CHECK(UnsavedBackup::read(copy)->text == "A");
    f.workspace.restore(std::nullopt, {{f.file("b"), [copy] { return UnsavedBackup::read(copy); }}}, [] {});
    f.runAll();
    for (const auto& file : f.session.files())
    {
        CHECK(file->buffer.encoding() == Encoding::Utf16Be);
        CHECK(file->buffer.modified());
    }
    CHECK(f.session.files().size() == 2);
}
