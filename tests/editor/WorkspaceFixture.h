#pragma once

// Shared by the tests of FileSession and Workspace. Include doctest first.

#include "editor/Workspace.h"

#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace osmium::editor::testing {

// A workspace on real files in a scratch folder, with a hand-cranked worker
// pool (a job runs when the test says so) and scripted answers.
struct Fixture
{
    std::filesystem::path folder;
    std::deque<FileSession::Job> jobs;
    std::deque<UnsavedChoice> answers; // given in order; running out fails the test
    int asked = 0;
    bool overwrite = false; // the answer about files changed on disk
    int askedOverwrite = 0;
    int activeChanges = 0;
    std::string saved; // the names of files saved, in order
    Workspace workspace;
    FileSession& session;

    Fixture()
        : folder(std::filesystem::temp_directory_path() / "osmium-session-test"),
          workspace(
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
                  .askOverwrite =
                      [this](const std::filesystem::path&) {
                          ++askedOverwrite;
                          return overwrite;
                      },
                  .saved = [this](const std::filesystem::path& path) { saved += path.filename().string(); },
                  .watch = [] {},
                  .activeChanged = [this] { ++activeChanges; },
                  .changed = [] {},
              },
              4),
          session(workspace.files())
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
    // The active tab's text, or "none".
    std::string text() const
    {
        return workspace.activeTab() ? buffer().text().text() : "none";
    }
    const Buffer& buffer() const
    {
        return workspace.activeTab()->view()->file.buffer;
    }
    void type(const char* typed)
    {
        workspace.activeTab()->view()->state.type(typed);
    }
    void save()
    {
        session.save(workspace.activeTab()->view()->file.number);
    }
    // The focused pane's tabs, by their files' names, in order.
    std::string tabs() const
    {
        return tabsOf(workspace.focusedPane());
    }
    static std::string tabsOf(const Pane& pane)
    {
        std::string out;
        for (const auto& tab : pane.tabs)
        {
            out += tab->view() ? tab->view()->file.buffer.path().filename().string() : "#";
        }
        return out;
    }
    // The number of the focused pane's tab at an index.
    uint64_t tab(size_t index) const
    {
        return workspace.focusedPane().tabs[index]->number;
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
    // Opens each named file (one letter each), and returns the number of the
    // last one's tab.
    uint64_t load(std::string_view names)
    {
        for (char name : names)
        {
            session.open(file(std::string(1, name).c_str()));
            runAll();
        }
        return workspace.activeTab()->number;
    }
};

} // namespace osmium::editor::testing
