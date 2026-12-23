// Noticing changes on disk: the real thing, so these wait a little.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "project/FolderWatcher.h"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>

using namespace osmium::project;

namespace {

struct Fixture
{
    std::filesystem::path top = std::filesystem::temp_directory_path() / "osmium-watcher-test";
    std::mutex mutex;
    std::condition_variable reported;
    std::map<std::filesystem::path, FolderChange> changes;
    std::unique_ptr<FolderWatcher> watcher;

    Fixture()
    {
        std::filesystem::remove_all(top);
        std::filesystem::create_directories(top / "a" / "deep");
        std::filesystem::create_directories(top / "b");
        std::ofstream(top / "a" / "old.txt") << "x";
        auto created = FolderWatcher::create([this](std::vector<FolderChange> some) {
            std::lock_guard lock(mutex);
            for (const FolderChange& change : some)
            {
                FolderChange& known = changes[change.folder];
                known.entries |= change.entries;
                known.rules |= change.rules;
            }
            reported.notify_all();
        });
        REQUIRE(created);
        watcher = std::move(*created);
    }
    ~Fixture()
    {
        watcher.reset();
        std::error_code ignored;
        std::filesystem::remove_all(top, ignored);
    }

    void watch(std::vector<std::filesystem::path> folders)
    {
        watcher->setFolders(folders, top);
    }
    // Waits for a folder to be reported, with entries if that's asked for.
    bool hears(const std::filesystem::path& folder, bool entries, bool rules = false)
    {
        std::unique_lock lock(mutex);
        return reported.wait_for(lock, std::chrono::seconds(5), [&] {
            auto found = changes.find(folder);
            return found != changes.end() && found->second.entries >= entries && found->second.rules >= rules;
        });
    }
    // What was reported by now, after everything has had time to arrive.
    bool heard(const std::filesystem::path& folder)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        std::lock_guard lock(mutex);
        return changes.contains(folder);
    }
    void forget()
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        std::lock_guard lock(mutex);
        changes.clear();
    }
};

} // namespace

TEST_CASE("watcher: files that are created, written, renamed and deleted")
{
    Fixture f;
    f.watch({f.top, f.top / "a"});
    std::ofstream(f.top / "a" / "new.txt") << "x";
    CHECK(f.hears(f.top / "a", true));
    f.forget();
    std::ofstream(f.top / "a" / "old.txt") << "more";
    CHECK(f.hears(f.top / "a", false));
    CHECK(!f.changes[f.top / "a"].entries);
    CHECK(!f.changes[f.top / "a"].rules);
    f.forget();
    std::filesystem::rename(f.top / "a" / "old.txt", f.top / "a" / "newer.txt");
    CHECK(f.hears(f.top / "a", true));
    f.forget();
    std::filesystem::remove(f.top / "a" / "newer.txt");
    CHECK(f.hears(f.top / "a", true));
    f.forget();
    std::ofstream(f.top / ".gitignore") << "x";
    CHECK(f.hears(f.top, true, true));
    CHECK(!f.heard(f.top / "a"));
}

TEST_CASE("watcher: only the folders asked for, whether or not they're in the top one")
{
    Fixture f;
    std::filesystem::path outside = std::filesystem::temp_directory_path() / "osmium-watcher-test-outside";
    std::filesystem::create_directories(outside);
    f.watch({f.top, f.top / "a", outside, f.top / "missing"});
    std::ofstream(f.top / "b" / "x") << "x";
    std::ofstream(f.top / "a" / "deep" / "x") << "x";
    std::ofstream(outside / "x") << "x";
    CHECK(f.hears(outside, true));
    CHECK(!f.heard(f.top / "b"));
    CHECK(!f.heard(f.top / "a" / "deep"));
    f.watch({f.top / "b"});
    f.forget();
    std::ofstream(outside / "y") << "x";
    std::ofstream(f.top / "a" / "y") << "x";
    std::ofstream(f.top / "b" / "y") << "x";
    CHECK(f.hears(f.top / "b", true));
    CHECK(!f.heard(outside));
    CHECK(!f.heard(f.top / "a"));
    std::filesystem::remove_all(outside);
}

TEST_CASE("watcher: a folder that's deleted, and made again")
{
    Fixture f;
    f.watch({f.top, f.top / "b"});
    std::filesystem::remove(f.top / "b"); // possible although it's watched
    CHECK(f.hears(f.top, true));
    f.forget();
    std::filesystem::create_directories(f.top / "b");
    CHECK(f.hears(f.top, true));
    f.watch({f.top, f.top / "b"});
    f.forget();
    std::ofstream(f.top / "b" / "x") << "x";
    CHECK(f.hears(f.top / "b", true));
    // Moved away: what happens in it there is of no interest.
    std::filesystem::rename(f.top / "b", f.top / "c");
    f.forget();
    std::ofstream(f.top / "c" / "y") << "x";
    CHECK(!f.heard(f.top / "b"));
}

TEST_CASE("watcher: many changes at once")
{
    Fixture f;
    f.watch({f.top / "a"});
    for (int i = 0; i < 3000; ++i)
    {
        std::ofstream(f.top / "a" / ("a rather long name, to fill the buffer " + std::to_string(i))) << "x";
    }
    CHECK(f.hears(f.top / "a", true));
}
