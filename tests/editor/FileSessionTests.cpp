#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/FileSession.h"

#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using osmium::editor::FileSession;
using osmium::editor::UnsavedChoice;

namespace {

// A session on real files in a scratch folder, with a hand-cranked worker
// pool (a job runs when the test says so) and scripted answers.
struct Fixture
{
    std::filesystem::path folder;
    std::deque<FileSession::Job> jobs;
    std::deque<UnsavedChoice> answers; // given in order; running out fails the test
    int asked = 0;
    int activeChanges = 0;
    std::string saved; // the names of files saved, in order
    FileSession session;

    Fixture()
        : folder(std::filesystem::temp_directory_path() / "osmium-session-test"),
          session(
              {
                  .runInBackground = [this](FileSession::Job job) { jobs.push_back(std::move(job)); },
                  .askUnsaved =
                      [this](const std::filesystem::path&) {
                          ++asked;
                          if (answers.empty())
                          {
                              FAIL_CHECK("asked about unsaved changes unexpectedly");
                              return UnsavedChoice::Cancel;
                          }
                          UnsavedChoice answer = answers.front();
                          answers.pop_front();
                          return answer;
                      },
                  .activeChanged = [this] { ++activeChanges; },
                  .saved = [this](const std::filesystem::path& path) { saved += path.filename().string(); },
                  .changed = [] {},
              },
              4)
    {
        std::filesystem::remove_all(folder);
        std::filesystem::create_directories(folder);
        std::ofstream(file("a"), std::ios::binary) << "A";
        std::ofstream(file("b"), std::ios::binary) << "B";
        std::ofstream(file("c"), std::ios::binary) << "C";
    }
    ~Fixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
    }

    std::filesystem::path file(const char* name) const
    {
        return folder / name;
    }
    std::string onDisk(const char* name) const
    {
        std::ifstream stream(file(name), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    // The active file's text, or "none".
    std::string text() const
    {
        return session.activeBuffer() ? session.activeBuffer()->text().text() : "none";
    }
    void type(const char* typed)
    {
        session.activeBuffer()->type(typed);
    }
    // The open files' names, in tab order.
    std::string tabs() const
    {
        std::string out;
        for (const auto& open : session.files())
        {
            out += open->buffer.path().filename().string();
        }
        return out;
    }
    // Runs the oldest job, and what it returns.
    void runJob()
    {
        REQUIRE(!jobs.empty());
        FileSession::Job job = std::move(jobs.front());
        jobs.pop_front();
        job()();
    }
    void runAll()
    {
        while (!jobs.empty())
        {
            runJob();
        }
    }
    // Opens each named file (one letter each), and returns the last one's
    // number.
    uint64_t load(std::string_view names)
    {
        for (char name : names)
        {
            session.open(file(std::string(1, name).c_str()));
            runAll();
        }
        return session.activeNumber();
    }
};

} // namespace

TEST_CASE("session: open, edit and save")
{
    Fixture f;
    CHECK(f.session.activeBuffer() == nullptr);
    CHECK(f.session.activeNumber() == 0);
    f.load("a");
    CHECK(f.activeChanges == 1);
    CHECK(f.text() == "A");
    f.type("1");
    f.session.save();
    CHECK(f.session.activeBuffer()->modified()); // not until it's written
    f.runAll();
    CHECK(!f.session.activeBuffer()->modified());
    CHECK(f.onDisk("a") == "1A");
    CHECK(f.saved == "a");
}

TEST_CASE("session: a file that can't be opened changes nothing")
{
    Fixture f;
    f.load("a");
    f.session.open(f.file("missing"));
    f.runAll();
    CHECK(f.tabs() == "a");
    CHECK(f.text() == "A");
    REQUIRE(f.session.message());
    CHECK(f.session.message()->isError);
}

TEST_CASE("session: each file opens in its own tab, once")
{
    Fixture f;
    uint64_t a = f.load("a");
    f.type("1");
    f.load("b");
    CHECK(f.tabs() == "ab");
    CHECK(f.text() == "B");
    CHECK(f.asked == 0); // nothing went away
    f.load("a"); // open already
    CHECK(f.tabs() == "ab");
    CHECK(f.session.activeNumber() == a);
    CHECK(f.text() == "1A"); // with its unsaved change
    // By another name for the same file.
    f.load("b");
    f.session.open(f.folder / "." / "a");
    CHECK(f.jobs.empty());
    CHECK(f.session.activeNumber() == a);
}

TEST_CASE("session: of several files loading, the last asked for is active")
{
    Fixture f;
    f.session.open(f.file("a"));
    f.session.open(f.file("b"));
    f.session.open(f.file("b")); // twice, before it has loaded
    std::swap(f.jobs[0], f.jobs[2]); // and they finish out of order
    f.runAll();
    CHECK(f.tabs() == "ba");
    CHECK(f.text() == "B");
}

TEST_CASE("session: going through recent files")
{
    Fixture f;
    f.load("abc");
    // One press goes to the previous file, and another back again.
    f.session.switchRecent(true);
    f.session.finishSwitch();
    CHECK(f.text() == "B");
    f.session.switchRecent(true);
    f.session.finishSwitch();
    CHECK(f.text() == "C");
    // Pressed again before finishing: further back, then round to the start.
    f.session.switchRecent(true);
    f.session.switchRecent(true);
    CHECK(f.text() == "A");
    f.session.switchRecent(true);
    CHECK(f.text() == "C");
    f.session.switchRecent(false);
    CHECK(f.text() == "A");
    f.session.finishSwitch(); // now a, c, b
    f.session.switchRecent(true);
    CHECK(f.text() == "C");
}

TEST_CASE("session: closing goes back to the most recently active file")
{
    Fixture f;
    f.load("abc");
    f.session.activate(f.session.files()[0]->number);
    f.session.close(f.session.activeNumber());
    CHECK(f.tabs() == "bc");
    CHECK(f.text() == "C");
    f.session.close(f.session.files()[0]->number); // not the active one
    CHECK(f.tabs() == "c");
    CHECK(f.text() == "C");
    f.session.close(f.session.activeNumber());
    CHECK(f.tabs() == "");
    CHECK(f.text() == "none");
    CHECK(f.asked == 0);
    f.session.close(99); // no such file
    f.session.save();    // nothing to save
    CHECK(f.jobs.empty());
}

TEST_CASE("session: closing a changed file asks")
{
    Fixture f;
    f.load("ab");
    uint64_t a = f.session.files()[0]->number;
    f.session.activate(a);
    f.type("1");
    f.session.activate(f.session.files()[1]->number);
    SUBCASE("save")
    {
        f.answers = {UnsavedChoice::Save};
        f.session.close(a);
        CHECK(f.session.activeNumber() == a); // shown, for the question
        CHECK(f.tabs() == "ab");              // until it's saved
        f.runAll();
        CHECK(f.tabs() == "b");
        CHECK(f.onDisk("a") == "1A");
    }
    SUBCASE("discard")
    {
        f.answers = {UnsavedChoice::Discard};
        f.session.close(a);
        CHECK(f.tabs() == "b");
        CHECK(f.onDisk("a") == "A");
    }
    SUBCASE("cancel")
    {
        f.answers = {UnsavedChoice::Cancel};
        f.session.close(a);
        CHECK(f.tabs() == "ab");
        CHECK(f.text() == "1A");
    }
    CHECK(f.asked == 1);
}

TEST_CASE("session: a save writes its own file's text, as it was when asked for")
{
    Fixture f;
    f.load("a");
    f.type("1");
    f.session.save();
    f.type("2");
    f.session.save(); // waits for the first
    f.type("3");
    f.load("b"); // runs everything
    CHECK(f.text() == "B");
    CHECK(f.onDisk("a") == "12A");
    CHECK(f.onDisk("b") == "B");
    CHECK(f.session.files()[0]->buffer.modified()); // the 3 isn't saved
}

TEST_CASE("session: closing waits for a running save, and asks about later edits")
{
    Fixture f;
    uint64_t a = f.load("a");
    f.type("1");
    f.session.save();
    f.session.close(a);
    f.session.close(a); // again: no second question
    CHECK(f.tabs() == "a");
    SUBCASE("no more edits: no question")
    {
        f.runAll();
        CHECK(f.tabs() == "");
        CHECK(f.asked == 0);
    }
    SUBCASE("edited while saving")
    {
        f.type("2");
        f.answers = {UnsavedChoice::Cancel};
        f.runAll();
        CHECK(f.tabs() == "a");
        CHECK(f.text() == "12A");
        CHECK(f.asked == 1);
    }
}

TEST_CASE("session: closing two files at once closes both")
{
    Fixture f;
    f.load("abc");
    for (int i : {0, 1})
    {
        f.session.activate(f.session.files()[i]->number);
        f.type("1");
    }
    f.answers = {UnsavedChoice::Save, UnsavedChoice::Save};
    f.session.close(f.session.files()[0]->number);
    f.session.close(f.session.files()[1]->number);
    f.runAll();
    CHECK(f.tabs() == "c");
    CHECK(f.onDisk("a") == "1A");
    CHECK(f.onDisk("b") == "1B");
}

TEST_CASE("session: quitting asks about each changed file")
{
    Fixture f;
    bool quit = false;
    auto quitting = [&] { f.session.whenAllHandled([&] { quit = true; }); };
    f.load("abc");
    for (int i : {0, 2}) // b stays unchanged
    {
        f.session.activate(f.session.files()[i]->number);
        f.type("1");
    }
    SUBCASE("save one, discard the other")
    {
        f.answers = {UnsavedChoice::Save, UnsavedChoice::Discard};
        quitting();
        CHECK(!quit); // still saving
        f.runAll();
        CHECK(quit);
        CHECK(f.asked == 2); // the discarded one isn't asked about again
        CHECK(f.onDisk("a") == "1A");
        CHECK(f.onDisk("c") == "C");
    }
    SUBCASE("cancel at the second")
    {
        f.answers = {UnsavedChoice::Discard, UnsavedChoice::Cancel};
        quitting();
        f.runAll();
        CHECK(!quit);
        CHECK(f.tabs() == "abc"); // nothing lost, the discarded one included
        CHECK(f.session.files()[0]->buffer.modified());
        CHECK(f.text() == "1C"); // the file the question was about
    }
    SUBCASE("edited after answering")
    {
        f.answers = {UnsavedChoice::Save, UnsavedChoice::Discard, UnsavedChoice::Save};
        quitting();
        f.type("2"); // in c, just discarded, while a is being saved
        f.runAll();
        CHECK(quit);
        CHECK(f.asked == 3);
        CHECK(f.onDisk("c") == "12C");
    }
}

TEST_CASE("session: a failed save stops the close and the quit, and keeps the changes")
{
    Fixture f;
    bool quit = false;
    uint64_t a = f.load("a");
    f.type("1");
    // A folder in the file's place can't be written, whoever runs the test.
    std::filesystem::remove(f.file("a"));
    std::filesystem::create_directory(f.file("a"));
    f.answers = {UnsavedChoice::Save};
    SUBCASE("quit")
    {
        f.session.whenAllHandled([&] { quit = true; });
    }
    SUBCASE("close")
    {
        f.session.close(a);
    }
    f.runAll();
    CHECK(!quit);
    CHECK(f.saved == "");
    CHECK(f.text() == "1A");
    CHECK(f.session.activeBuffer()->modified());
    REQUIRE(f.session.message());
    CHECK(f.session.message()->isError);
}

TEST_CASE("session: Save As moves the file to its new path")
{
    Fixture f;
    uint64_t a = f.load("a");
    f.type("1");
    f.session.saveAs(a, f.file("new"));
    f.type("2");
    f.session.save(); // before the Save As is done: to the new path too
    f.session.open(f.file("new")); // open already, in effect
    f.runAll();
    CHECK(f.tabs() == "new");
    CHECK(!f.session.activeBuffer()->modified());
    CHECK(f.onDisk("new") == "12A");
    CHECK(f.onDisk("a") == "A");
}

TEST_CASE("session: Save As for a file in the background, a closed one, or a taken path")
{
    Fixture f;
    uint64_t a = f.load("a");
    f.type("1");
    uint64_t b = f.load("b");
    f.session.saveAs(a, f.file("new")); // chosen before switching to b
    f.runAll();
    CHECK(f.onDisk("new") == "1A");
    CHECK(f.text() == "B");

    f.session.saveAs(a, f.file("b"));
    CHECK(f.jobs.empty());
    CHECK(f.session.message()->isError);
    CHECK(f.onDisk("b") == "B");

    f.session.close(b);
    f.session.saveAs(b, f.file("other"));
    CHECK(f.jobs.empty());
    CHECK(f.session.message()->isError);
}

TEST_CASE("session: files with the same name are told apart by their folder")
{
    std::vector<std::filesystem::path> paths = {"/x/app/main.cpp", "/x/tool/main.cpp", "/x/app/other.h"};
    std::vector<std::string> expected = {"main.cpp (app)", "main.cpp (tool)", "other.h"};
    CHECK(osmium::editor::shortNames(paths) == expected);
}

TEST_CASE("session: another tab width reaches open files, and one that's still loading")
{
    Fixture f;
    std::ofstream(f.file("a"), std::ios::binary) << "\tx";
    std::ofstream(f.file("b"), std::ios::binary) << "\tx";
    f.session.open(f.file("a"));
    f.runAll();
    f.session.open(f.file("b"));
    f.session.setTabWidth(8);
    CHECK(f.session.activeBuffer()->widestLine() == 9);
    f.runAll();
    CHECK(f.text() == "\tx");
    CHECK(f.tabs() == "ab");
    CHECK(f.session.activeBuffer()->tabWidth() == 8);
    CHECK(f.session.activeBuffer()->widestLine() == 9);
}
