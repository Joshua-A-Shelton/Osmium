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
              .watch = [] {},
              .userIgnoreFile = folder / ".git" / "for-tests",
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
    // The rows below the root, indented, ignored ones with "~", the selected
    // one with a star:
    // "Docs/ src/ -app/ -main.cpp* ...".
    std::string show() const
    {
        const FileTree& tree = *project.tree();
        std::string out;
        for (size_t i = 1; i < tree.rows().size(); ++i)
        {
            const FileTree::Row& row = tree.rows()[i];
            out += std::string(i > 1 ? " " : "") + std::string(row.depth - 1, '-') +
                   osmium::pathText(row.node->name) + (row.node->isFolder ? "/" : "") + (row.node->isIgnored ? "~" : "") +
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

TEST_CASE("project: folders are read when they're expanded")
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
    CHECK(f.show() == "Docs/ empty/ src/* -app/ -main.cpp .gitignore A.txt b.txt c.txt");
    CHECK(f.jobs.size() == 1); // but it may have changed
    uint64_t version = f.project.version();
    f.runAll();
    CHECK(f.project.version() == version); // it hasn't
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

TEST_CASE("project: ignored files are marked, by all the lists that apply")
{
    Fixture f;
    auto write = [&](const char* path, const char* text) {
        std::filesystem::create_directories((f.folder / path).parent_path());
        std::ofstream(f.folder / path) << text;
    };
    write(".git/info/exclude", "A.txt\n");
    write(".git/for-tests", "c.txt\n*.h\n");
    write(".gitignore", "/Docs/\n!c.txt\n");
    write("Docs/new/x.txt", "x");
    write("src/.gitignore", "*.cpp\n!x.h\n");
    write("src/vendor/.git/HEAD", "x"); // a repository of its own
    write("src/vendor/a.cpp", "x");
    write("src/vendor/b.h", "x");
    auto expand = [&](const char* name) {
        f.selectName(name);
        f.project.expandSelected();
        f.runAll();
    };
    f.project.open(f.folder);
    f.runAll();
    CHECK(f.show() == "Docs/~ empty/ src/ .gitignore A.txt~ b.txt c.txt");
    expand("src");
    expand("app");
    expand("vendor");
    expand("Docs");
    expand("new"); // everything in an ignored folder
    f.project.select(0);
    CHECK(f.show() == "Docs/~ -new/~ --x.txt~ empty/ src/ -app/ --x.h -vendor/ --a.cpp --b.h~ -.gitignore "
                      "-main.cpp~ .gitignore A.txt~ b.txt c.txt");
    // Opened from within, the lists further up still count. That the folder
    // is ignored itself doesn't.
    f.project.open(f.folder / "src" / "app");
    f.runAll();
    CHECK(f.show() == "x.h");
    std::filesystem::remove(f.folder / "src" / ".gitignore");
    f.project.open(f.folder / "src" / "app");
    f.runAll();
    CHECK(f.show() == "x.h~");
    f.project.open(f.folder / "Docs");
    f.runAll();
    CHECK(f.show() == "new/");
}

TEST_CASE("project: changes on disk show up, and the rest stays as it is")
{
    Fixture f;
    auto changed = [&](const std::filesystem::path& folder, bool entries, bool rules) {
        FolderChange change{folder, entries, rules};
        f.project.foldersChanged({&change, 1});
    };
    auto expand = [&](const char* name) {
        f.selectName(name);
        f.project.expandSelected();
        f.runAll();
    };
    changed(f.folder, true, true); // with no folder open
    f.project.open(f.folder);
    f.runAll();
    expand("src");
    expand("app");
    f.selectName("b.txt");
    CHECK(f.project.foldersToWatch() ==
          std::vector{f.folder, f.folder / "src", f.folder / "src" / "app"});

    SUBCASE("created and deleted")
    {
        std::ofstream(f.folder / "B2.txt") << "x";
        std::filesystem::create_directories(f.folder / "aaa");
        std::filesystem::remove(f.folder / "c.txt");
        f.project.tree()->scroll = 2.5; // at src
        changed(f.folder, true, false);
        f.runAll();
        CHECK(f.show() == "aaa/ Docs/ empty/ src/ -app/ --x.h -main.cpp .gitignore A.txt b.txt* B2.txt");
        CHECK(f.project.tree()->scroll == 3.5);
        std::filesystem::remove(f.folder / "b.txt");
        changed(f.folder, true, false);
        f.runAll();
        CHECK(f.show().ends_with("A.txt B2.txt*")); // the next one
    }
    SUBCASE("only written to: there's nothing to read")
    {
        changed(f.folder, false, false);
        CHECK(f.jobs.empty());
        changed(f.folder / "Docs", true, true); // not expanded
        changed(f.folder / "nowhere", true, true);
        CHECK(f.jobs.empty());
    }
    SUBCASE("a folder that's expanded, with the selection in it, is deleted")
    {
        f.selectName("x.h");
        std::filesystem::remove_all(f.folder / "src");
        changed(f.folder / "src" / "app", true, true);
        changed(f.folder / "src", true, true);
        changed(f.folder, true, false);
        f.runAll();
        CHECK(f.show() == "Docs/ empty/ .gitignore* A.txt b.txt c.txt");
        CHECK(f.failures.empty());
        CHECK(f.project.foldersToWatch() == std::vector{f.folder});
    }
    SUBCASE("a file takes the place of a folder")
    {
        std::filesystem::remove_all(f.folder / "src");
        std::ofstream(f.folder / "src") << "x";
        changed(f.folder, true, false);
        f.runAll();
        CHECK(f.show() == "Docs/ empty/ .gitignore A.txt b.txt* c.txt src");
    }
    SUBCASE("changed again while it's being read")
    {
        changed(f.folder, true, false);
        changed(f.folder, true, false);
        changed(f.folder, true, true);
        CHECK(f.jobs.size() == 1);
        std::function<void()> finish = f.jobs.front()();
        f.jobs.pop_front();
        std::ofstream(f.folder / "z") << "x"; // too late for that job
        finish();
        CHECK(!f.show().ends_with("z"));
        f.runAll();
        CHECK(f.show().ends_with("z"));
    }
    SUBCASE(".gitignore, for everything below it")
    {
        std::ofstream(f.folder / ".gitignore") << "*.h\n/b.txt\n";
        changed(f.folder, false, true);
        f.runAll();
        CHECK(f.show().contains("--x.h~ -main.cpp .gitignore A.txt b.txt~*"));
        // Also in one that's collapsed meanwhile, once it's seen again.
        f.selectName("src");
        f.project.collapseSelected();
        CHECK(f.project.foldersToWatch() == std::vector{f.folder});
        std::ofstream(f.folder / ".gitignore") << "*.cpp\n";
        changed(f.folder, false, true);
        f.runAll();
        std::ofstream(f.folder / "src" / "app" / "new") << "x";
        f.project.expandSelected();
        f.runAll();
        CHECK(f.show().contains("src/* -app/ --new --x.h -main.cpp~ .gitignore A.txt b.txt"));
    }
}
