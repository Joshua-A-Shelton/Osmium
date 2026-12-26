// The servers' lifecycle, with the server of TestProgram.cpp: for each file
// it reports the text it has of it, as an error.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "ServersFixture.h"

#include <string>

using namespace osmium;
using namespace osmium::editor;
using namespace std::chrono_literals;

using Setup = testing::ServersFixture;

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

TEST_CASE("servers: questions about a place")
{
    Setup s;
    std::ofstream(s.f.file("a"), std::ios::binary) << "one\nmany e\nunknown\nwait\n";
    s.f.load("a");
    const Buffer& buffer = s.f.buffer();
    CHECK(s.servers.hover(buffer, 0, [](auto) {}) == 0); // there's no server yet
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") != "none"; }));
    CHECK(s.servers.suggestionStarters(buffer) == ".:");

    std::vector<LanguageServers::Definition> found;
    bool answered = false;
    auto ask = [&](size_t offset) {
        answered = false;
        found.clear();
        REQUIRE(s.servers.findDefinition(buffer, offset, [&](std::vector<LanguageServers::Definition> places) {
            answered = true;
            found = std::move(places);
        }) != 0);
        REQUIRE(s.wait([&] { return answered; }));
    };
    ask(5); // the "a" of "many"
    REQUIRE(found.size() == 2);
    ask(9); // its "e"
    REQUIRE(found.size() == 2);
    CHECK(found[1].at == lsp::Position{0, 2});
    CHECK(found[1].file.filename() == "a");
    ask(12);
    CHECK(found.empty());
    ask(2); // it's defined there: the declaration instead
    REQUIRE(found.size() == 1);
    CHECK(found[0].at == lsp::Position{0, 0});

    // It's asked about the text as it is now.
    s.f.type("x");
    std::optional<LanguageServers::Hover> hover;
    REQUIRE(s.servers.hover(buffer, 1, [&](std::optional<LanguageServers::Hover> about) { hover = std::move(about); }) != 0);
    REQUIRE(s.wait([&] { return hover.has_value(); }));
    CHECK(hover->text == "xone");
    CHECK(hover->range == TextRange{0, 4});
    std::vector<Suggestion> suggestions;
    REQUIRE(s.servers.suggest(buffer, 2, [&](std::vector<Suggestion> some) { suggestions = std::move(some); }) != 0);
    REQUIRE(s.wait([&] { return !suggestions.empty(); }));
    CHECK(suggestions[0].name == "xo!");
}

TEST_CASE("servers: references and implementations")
{
    using Kind = LanguageServers::Reference::Kind;
    Setup s;
    std::ofstream(s.f.file("a"), std::ios::binary) << "x y\ndecl x\ndef x\n";
    std::ofstream(s.f.file("b"), std::ios::binary) << "impl x\nx\n";
    s.f.load("a");
    s.f.load("b");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") != "none" && s.problem("b") != "none"; }));
    const Buffer& buffer = s.file("a")->buffer;
    std::optional<LanguageServers::References> references;
    REQUIRE(s.servers.findReferences(buffer, 0, [&](LanguageServers::References r) { references = std::move(r); }) != 0);
    REQUIRE(s.wait([&] { return references.has_value(); }));
    CHECK_FALSE(references->isCut);
    std::vector<Kind> kinds;
    for (const LanguageServers::Reference& reference : references->found)
    {
        kinds.push_back(reference.kind);
    }
    CHECK(kinds == std::vector{Kind::Use, Kind::Declaration, Kind::Definition, Kind::Overriding, Kind::Use});
    CHECK(references->found[2].range == lsp::Range{{2, 4}, {2, 5}});

    std::vector<LanguageServers::Definition> found;
    REQUIRE(s.servers.findImplementations(buffer, 0, [&](std::vector<LanguageServers::Definition> places) {
        found = std::move(places);
    }) != 0);
    REQUIRE(s.wait([&] { return !found.empty(); }));
    CHECK(found.size() == 1);
    CHECK(found[0].file.filename() == "b");
}

TEST_CASE("servers: renaming, while the server keeps the old text")
{
    Setup s;
    std::ofstream(s.f.file("a"), std::ios::binary) << "one two one";
    s.f.load("a");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") != "none"; }));
    const Buffer& buffer = s.f.buffer();
    s.servers.hold(s.file("a")->number);
    s.f.type("zz"); // "zzone two one"
    s.servers.update();
    std::optional<Result<LanguageServers::Renaming>> renaming;
    auto ask = [&](const std::string& name) {
        renaming.reset();
        REQUIRE(s.servers.rename(buffer, 8, name, [&](Result<LanguageServers::Renaming> r) { renaming = std::move(r); }) !=
                0);
        REQUIRE(s.wait([&] { return renaming.has_value(); }));
    };
    ask("1");
    REQUIRE_FALSE(*renaming);
    CHECK(renaming->error().message == "not a name");
    ask("three");
    REQUIRE(*renaming);
    REQUIRE((*renaming)->files.size() == 1);
    REQUIRE((*renaming)->files[0].edits.size() == 2);
    CHECK((*renaming)->files[0].edits[1].range == lsp::Range{{0, 8}, {0, 11}});
    CHECK(s.problem("a") == "one two one");
    s.servers.release();
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") == "zzone two one"; }));
    CHECK(s.servers.findIfLocal(buffer, 0, [](bool) {}) == 0); // only clangd knows
}

TEST_CASE("servers: indexing")
{
    Setup s;
    std::ofstream(s.f.file("a"), std::ios::binary) << "index";
    s.f.load("a");
    const Buffer& buffer = s.f.buffer();
    CHECK_FALSE(s.servers.isIndexing(buffer));
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") != "none"; }));
    CHECK(s.servers.isIndexing(buffer));
    s.f.type("x");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.indexed > 0; }));
    CHECK_FALSE(s.servers.isIndexing(buffer));

    // Nobody is to wait for one that has ended.
    std::ofstream(s.f.file("b"), std::ios::binary) << "index";
    s.f.load("b");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("b") != "none"; }));
    CHECK(s.servers.isIndexing(s.f.buffer()));
    s.servers.setEnabled(false);
    CHECK(s.indexed == 2);
    CHECK_FALSE(s.servers.isIndexing(s.f.buffer()));
}

TEST_CASE("servers: a question that's cancelled, or whose server ends")
{
    Setup s;
    std::ofstream(s.f.file("a"), std::ios::binary) << "one\nwait";
    s.f.load("a");
    s.servers.update();
    REQUIRE(s.wait([&] { return s.problem("a") != "none"; }));
    int answers = 0;
    auto count = [&](std::optional<LanguageServers::Hover>) { ++answers; };
    LanguageServers::Question first = s.servers.hover(s.f.buffer(), 0, count);
    s.servers.cancel(first);
    s.servers.cancel(first); // does no harm
    s.servers.hover(s.f.buffer(), 1, count);
    REQUIRE(s.wait([&] { return answers > 0; }));
    LanguageServers::Question waiting = s.servers.hover(s.f.buffer(), 5, count);
    REQUIRE(waiting != 0);
    s.servers.setEnabled(false);
    s.servers.cancel(waiting);
    CHECK(answers == 1);
}
