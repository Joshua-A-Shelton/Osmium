#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "WorkspaceFixture.h"
#include "editor/ProblemList.h"
#include "editor/WrappedText.h"

#include <string>

using namespace osmium;
using namespace osmium::editor;

namespace {

struct Setup
{
    testing::Fixture f;
    ProblemList list{f.session};

    // Each letter is a problem, at its place in the text: e, w or h.
    void set(const char* name, std::string_view problems)
    {
        for (const auto& file : f.session.files())
        {
            if (file->buffer.path().filename() == name)
            {
                std::vector<Problem> all;
                for (size_t i = 0; i < problems.size(); ++i)
                {
                    lsp::Severity severity = problems[i] == 'e'   ? lsp::Severity::Error
                                             : problems[i] == 'w' ? lsp::Severity::Warning
                                                                  : lsp::Severity::Hint;
                    all.push_back({{i, i + 1}, severity, problems[i] + std::to_string(i), ""});
                }
                file->problems.set(all);
            }
        }
        list.update();
    }
    // "a[e0 h1]", with the selected row in < >.
    std::string shown()
    {
        std::string text;
        for (size_t i = 0; i < list.rowCount(); ++i)
        {
            ProblemList::Row row = list.row(i);
            std::string one = row.problem ? row.problem->message : row.file->buffer.path().filename().string() + ":";
            text += (i > 0 ? " " : "") + (i == list.selected() ? "<" + one + ">" : one);
        }
        return text;
    }
};

} // namespace

TEST_CASE("problem list: by file, with hints last")
{
    Setup s;
    CHECK_FALSE(s.list.update());
    CHECK(s.list.rowCount() == 0);
    s.f.load("cab");
    s.set("c", "hew");
    s.set("a", "h");
    CHECK(s.shown() == "a: h0 <c:> e1 w2 h0"); // the selection stayed with c
    CHECK(s.list.errorCount() == 1);
    CHECK(s.list.warningCount() == 1);
    CHECK_FALSE(s.list.update());

    s.list.moveSelection(2);
    CHECK(s.shown() == "a: h0 c: e1 <w2> h0");
    s.set("b", "e");
    CHECK(s.shown() == "a: h0 b: e0 c: e1 <w2> h0");
    s.set("c", "e");
    CHECK(s.shown() == "a: h0 b: e0 c: <e0>");
    s.list.toggle(5);
    CHECK(s.shown() == "a: h0 b: e0 <c:>");
    s.list.toggle(4);
    CHECK(s.shown() == "a: h0 b: e0 <c:> e0");
    s.set("c", "");
    CHECK(s.shown() == "a: h0 b: <e0>");
    s.list.moveSelection(-10);
    CHECK(s.shown() == "<a:> h0 b: e0");
    s.list.moveSelection(10);
    CHECK(s.shown() == "a: h0 b: <e0>");
    s.f.workspace.closeAllFiles();
    CHECK(s.list.update());
    CHECK(s.list.rowCount() == 0);
    CHECK(s.list.errorCount() == 0);
}

TEST_CASE("problem list: going through the errors and warnings")
{
    Setup s;
    CHECK_FALSE(s.list.next(std::nullopt, true));
    s.f.load("abc");
    uint64_t a = s.f.session.files()[0]->number;
    uint64_t b = s.f.session.files()[1]->number;
    uint64_t c = s.f.session.files()[2]->number;
    using Place = ProblemList::Place;
    s.set("b", "h");
    CHECK_FALSE(s.list.next(Place{b, 0}, true)); // only a hint
    s.set("a", "ehw");
    s.set("c", "he");
    CHECK(s.list.next(std::nullopt, true) == Place{a, 0});
    CHECK(s.list.next(Place{a, 0}, true) == Place{a, 2});
    CHECK(s.list.next(Place{a, 2}, true) == Place{c, 1});
    CHECK(s.list.next(Place{c, 1}, true) == Place{a, 0});
    CHECK(s.list.next(Place{b, 0}, true) == Place{c, 1}); // from one without any
    CHECK(s.list.next(Place{b, 0}, false) == Place{a, 2});
    CHECK(s.list.next(Place{a, 0}, false) == Place{c, 1});
    CHECK(s.list.next(Place{c, 1}, false) == Place{a, 2});
    s.set("c", "");
    CHECK(s.list.next(Place{a, 2}, true) == Place{a, 0}); // around, in the same file
}

TEST_CASE("wrapped text")
{
    auto wrap = [](std::string_view text, size_t mostLines = 100) {
        std::string joined;
        for (const std::string& line : wrapped(text, 10, mostLines, [](std::string_view t) { return static_cast<float>(t.size()); }))
        {
            joined += "[" + line + "]";
        }
        return joined;
    };
    CHECK(wrap("") == "");
    CHECK(wrap("short") == "[short]");
    CHECK(wrap("exactly 10") == "[exactly 10]");
    CHECK(wrap("some words to break") == "[some words][to break]");
    CHECK(wrap("averylongwordindeed is") == "[averylongw][ordindeed][is]");
    CHECK(wrap("two\n\nlines\n") == "[two][][lines]");
    CHECK(wrap("äöüäöüäöü") == "[äöüäö][üäöü]");
    CHECK(wrap("some words to break", 1) == "[some words…]");
    CHECK(wrap("  indented") == "[  indented]");
}
