#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"
#include "editor/PlaceHistory.h"

#include <format>

using namespace osmium::editor;

namespace {

// With files of 100 lines, "0\n" to "99\n".
struct Setup
{
    testing::Fixture f;
    PlaceHistory places{f.workspace};

    Setup()
    {
        std::string text;
        for (int i = 0; i < 100; ++i)
        {
            text += std::format("{:02}\n", i);
        }
        for (const char* name : {"a", "b"})
        {
            std::ofstream(f.file(name), std::ios::binary) << text;
        }
        open("a");
    }
    void open(const char* name)
    {
        f.load(name);
        places.update();
    }
    TextState& state()
    {
        return f.workspace.activeTab()->view()->state;
    }
    void move(size_t line, Jump jump)
    {
        state().jump = jump;
        state().setCursor(line * 3, false);
        places.update();
    }
    // Where it goes, as "a12", or "none".
    std::string go(bool forward)
    {
        std::optional<PlaceHistory::Place> place = places.go(forward);
        if (!place)
        {
            return "none";
        }
        f.session.open(place->path, [&, offset = place->offset](uint64_t) {
            places.update(); // it's in front already, but not at the place
            state().setCursor(*offset, false);
            state().jump = Jump::Yes;
            places.update();
        }, FileSession::OpenAs::AsItIs);
        f.runAll();
        return here();
    }
    std::string here()
    {
        const Buffer& buffer = f.buffer();
        return buffer.path().filename().string() + std::to_string(buffer.text().lineOf(state().primaryCursor().head));
    }
};

} // namespace

TEST_CASE("going back: jumps in a file")
{
    Setup s;
    CHECK(s.go(false) == "none");
    s.move(50, Jump::No); // with the keyboard
    CHECK(s.go(false) == "none");
    s.move(60, Jump::IfFar); // a click, but it's near
    CHECK(s.go(false) == "none");
    s.move(71, Jump::IfFar);
    s.move(72, Jump::No);
    s.move(75, Jump::Yes); // to a problem, say
    CHECK(s.go(false) == "a72");
    CHECK(s.go(false) == "a60");
    CHECK(s.go(false) == "none");
    CHECK(s.go(true) == "a72");
    CHECK(s.go(true) == "a75");
    CHECK(s.go(true) == "none");
    // Another jump: there's nothing ahead any more.
    CHECK(s.go(false) == "a72");
    s.move(5, Jump::Yes);
    CHECK(s.go(true) == "none");
    CHECK(s.go(false) == "a72");
    CHECK(s.go(false) == "a60");
}

TEST_CASE("going back: other files, even closed ones")
{
    Setup s;
    s.move(20, Jump::No);
    s.open("b");
    s.move(30, Jump::No);
    CHECK(s.go(false) == "a20");
    CHECK(s.go(true) == "b30");
    // The place stays on its text while that's edited.
    s.f.session.find(1)->buffer.edit({{0, 0, "new\nnew\n"}});
    CHECK(s.go(false) == "a22");
    CHECK(s.go(true) == "b30");
    s.f.answers = {UnsavedChoice::Discard};
    for (const auto& tab : s.f.workspace.focusedPane().tabs)
    {
        if (tab->view()->file.number == 1)
        {
            s.f.workspace.closeTab(tab->number);
            break;
        }
    }
    s.places.update();
    CHECK(s.f.session.files().size() == 1);
    CHECK(s.go(false).starts_with("a"));
    s.places.clear();
    CHECK(s.go(false) == "none");
}

TEST_CASE("going back: a file that's opened for a place in it")
{
    Setup s;
    s.move(10, Jump::No);
    s.places.expect(s.f.file("b"));
    s.open("b"); // it shows its start first
    s.move(40, Jump::Yes);
    CHECK(s.go(false) == "a10");
    CHECK(s.go(true) == "b40");

    // The user does something else before it's there.
    s.places.expect(s.f.file("c"));
    s.move(80, Jump::IfFar);
    s.move(1, Jump::IfFar);
    CHECK(s.go(false) == "b80");
    CHECK(s.go(false) == "b40");
}

TEST_CASE("going back: the last hundred")
{
    Setup s;
    for (int i = 0; i < 150; ++i)
    {
        s.move(i % 2 == 0 ? 20 : 90, Jump::IfFar);
    }
    int count = 0;
    while (s.go(false) != "none")
    {
        ++count;
    }
    CHECK(count == 100);
}
