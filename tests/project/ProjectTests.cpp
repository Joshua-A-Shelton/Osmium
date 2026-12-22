// The opened folder and its file tree, on real files in a scratch folder.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "project/Project.h"

#include <deque>
#include <filesystem>
#include <fstream>
#include <string>

using namespace osmium::project;

namespace {

struct Fixture
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-project-test";
    std::deque<Project::Job> jobs;
    std::string failures;
    Project project;

    Fixture()
        : project({
              .runInBackground = [this](Project::Job job) { jobs.push_back(std::move(job)); },
              .changed = [] {},
              .failed = [this](const std::string& message) { failures += message; },
          })
    {
        std::filesystem::remove_all(folder);
        for (const char* path : {"src/app", "Docs", ".git", "empty"})
        {
            std::filesystem::create_directories(folder / path);
        }
        for (const char* path : {"b.txt", "A.txt", "c.txt", ".gitignore", "src/main.cpp", "src/app/x.h", ".git/HEAD"})
        {
            std::ofstream(folder / path) << "x";
        }
    }
    ~Fixture()
    {
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
    }

    void runAll()
    {
        while (!jobs.empty())
        {
            Project::Job job = std::move(jobs.front());
            jobs.pop_front();
            job()();
        }
    }
    // The rows below the root, indented, the selected one with a star:
    // "Docs/ src/ -app/ -main.cpp* ...".
    std::string show() const
    {
        const FileTree& tree = *project.tree();
        std::string out;
        for (size_t i = 1; i < tree.rows().size(); ++i)
        {
            const FileTree::Row& row = tree.rows()[i];
            out += std::string(i > 1 ? " " : "") + std::string(row.depth - 1, '-') +
                   osmium::pathText(row.node->name) + (row.node->isFolder ? "/" : "") +
                   (i == tree.selected() ? "*" : "");
        }
        return out;
    }
    void selectName(const char* name)
    {
        for (size_t i = 0; i < project.tree()->rows().size(); ++i)
        {
            if (project.tree()->rows()[i].node->name == name)
            {
                project.select(i);
            }
        }
    }
};

} // namespace

TEST_CASE("project: a folder's contents are in order, without .git")
{
    Fixture f;
    CHECK(f.project.tree() == nullptr);
    f.project.open(f.folder);
    CHECK(f.project.tree()->rows().size() == 1); // still being read
    f.runAll();
    CHECK(f.show() == "Docs/ empty/ src/ .gitignore A.txt b.txt c.txt");
    CHECK(f.project.tree()->selected() == 0);
    CHECK(f.failures.empty());
}

TEST_CASE("project: folders are read once, when they're first expanded")
{
    Fixture f;
    f.project.open(f.folder);
    f.runAll();
    f.selectName("src");
    f.project.expandSelected();
    f.project.expandSelected(); // still being read
    CHECK(f.jobs.size() == 1);
    f.runAll();
    CHECK(f.show() == "Docs/ empty/ src/* -app/ -main.cpp .gitignore A.txt b.txt c.txt");
    f.project.expandSelected(); // into it
    f.project.expandSelected();
    f.runAll();
    CHECK(f.show() == "Docs/ empty/ src/ -app/* --x.h -main.cpp .gitignore A.txt b.txt c.txt");
    const FileTree& tree = *f.project.tree();
    CHECK(tree.pathOf(*tree.rows()[5].node) == f.folder / "src" / "app" / "x.h");
    // Collapsed and expanded again: what was in it is still known.
    f.project.collapseSelected();
    f.project.collapseSelected(); // to the parent
    f.project.collapseSelected();
    CHECK(f.show() == "Docs/ empty/ src/* .gitignore A.txt b.txt c.txt");
    f.project.expandSelected();
    CHECK(f.jobs.empty());
    CHECK(f.show() == "Docs/ empty/ src/* -app/ -main.cpp .gitignore A.txt b.txt c.txt");
    f.selectName("empty");
    f.project.expandSelected();
    f.runAll();
    f.project.expandSelected(); // nothing to go into
    CHECK(f.show().starts_with("Docs/ empty/* src/"));
}

TEST_CASE("project: the selection stays on its file, or goes to the folder that hides it")
{
    Fixture f;
    f.project.open(f.folder);
    f.runAll();
    f.selectName("src");
    f.project.expandSelected();
    f.runAll();
    f.selectName("b.txt");
    f.project.toggle(3); // src, above it
    CHECK(f.show() == "Docs/ empty/ src/ .gitignore A.txt b.txt* c.txt");
    f.project.toggle(3);
    CHECK(f.show() == "Docs/ empty/ src/ -app/ -main.cpp .gitignore A.txt b.txt* c.txt");
    f.selectName("main.cpp");
    f.project.toggle(3);
    CHECK(f.show() == "Docs/ empty/ src/* .gitignore A.txt b.txt c.txt");
    f.project.moveSelection(100);
    CHECK(f.show().ends_with("c.txt*"));
    f.project.moveSelection(-100);
    CHECK(f.project.tree()->selected() == 0);
    f.project.collapseSelected(); // even the root
    CHECK(f.project.tree()->rows().size() == 1);
}

TEST_CASE("project: a folder that can't be read is collapsed again, and can be retried")
{
    Fixture f;
    f.project.open(f.folder);
    f.runAll();
    std::filesystem::remove(f.folder / "empty");
    f.selectName("empty");
    f.project.expandSelected();
    f.runAll();
    CHECK(f.failures.contains("empty"));
    CHECK(!f.project.tree()->rows()[2].node->expanded);
    std::filesystem::create_directories(f.folder / "empty" / "new");
    f.project.expandSelected();
    f.runAll();
    CHECK(f.show().contains("empty/* -new/"));
}

TEST_CASE("project: another folder opened while one is being read")
{
    Fixture f;
    f.project.open(f.folder);
    f.project.open(f.folder / "src");
    f.runAll();
    CHECK(f.project.tree()->folder() == f.folder / "src");
    CHECK(f.show() == "app/ main.cpp");
    CHECK(f.project.tree()->find(f.folder / "src" / "main.cpp") != nullptr);
    CHECK(f.project.tree()->find(f.folder / "A.txt") == nullptr);
}
