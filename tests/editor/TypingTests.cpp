#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "TextHelpers.h"

#include "editor/Languages.h"
#include "editor/Typing.h"

#include <random>
#include <string>
#include <string_view>

using namespace osmium;
using namespace osmium::editor;
using namespace osmium::editor::testing;

namespace {

// A text with | for each cursor, or « and » around a selection.
struct Typist
{
    Languages languages;
    Buffer buffer;
    TextState state;
    Highlighter highlighter;
    bool closePairs = true;

    explicit Typist(std::string_view text, std::string_view file = "a.cpp", LineEnding ending = LineEnding::Lf)
        : buffer(makeBuffer(withoutMarks(text), nullptr, ending)), state(buffer), highlighter(buffer)
    {
        highlighter.setLexer(languages.lexerFor(std::filesystem::path(file)));
        place(text);
    }

    static std::string withoutMarks(std::string_view text)
    {
        std::string plain;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text.substr(i).starts_with("«") || text.substr(i).starts_with("»"))
            {
                ++i; // two bytes
            }
            else if (text[i] != '|')
            {
                plain += text[i];
            }
        }
        return plain;
    }
    void place(std::string_view text)
    {
        size_t offset = 0;
        size_t anchor = 0;
        bool isFirst = true;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text.substr(i).starts_with("«"))
            {
                anchor = offset;
                ++i;
            }
            else if (text.substr(i).starts_with("»"))
            {
                state.setSelection(anchor, offset);
                ++i;
            }
            else if (text[i] == '|')
            {
                isFirst ? state.setCursor(offset, false) : state.addCursor(offset);
                isFirst = false;
            }
            else
            {
                ++offset;
            }
        }
    }

    Typist& type(std::string_view text)
    {
        for (char c : text)
        {
            c == '\n'   ? breakLine(state, highlighter)
            : c == '\b' ? deleteLeft(state, highlighter, closePairs)
            : c == '\t' ? indent(state)
                        : typeText(state, highlighter, {&c, 1}, closePairs);
            checkCursors(state);
        }
        return *this;
    }
    Typist& paste(std::string_view text)
    {
        pasteText(state, highlighter, text);
        checkCursors(state);
        return *this;
    }
    Typist& comment()
    {
        toggleComment(state, highlighter);
        checkCursors(state);
        return *this;
    }
    // The text with its cursors marked as above.
    std::string shown() const
    {
        std::string text = textOf(buffer);
        for (size_t i = state.cursors().size(); i-- > 0;)
        {
            const Cursor& c = state.cursors()[i];
            text.insert(c.end(), c.hasSelection() ? "»" : "|");
            c.hasSelection() ? void(text.insert(c.start(), "«")) : void();
        }
        return text;
    }
};

std::string typed(std::string_view before, std::string_view text, std::string_view file = "a.cpp")
{
    return Typist(before, file).type(text).shown();
}

std::string pasted(std::string_view before, std::string_view text)
{
    return Typist(before).paste(text).shown();
}

} // namespace

TEST_CASE("typing: closing pairs")
{
    CHECK(typed("|", "f(") == "f(|)");
    CHECK(typed("|", "f(a[1])") == "f(a[1])|");
    CHECK(typed("|", "s = \"a\";") == "s = \"a\";|");
    CHECK(typed("|", "c = 'a';") == "c = 'a';|");
    CHECK(typed("| x", "(") == "(|) x");
    CHECK(typed("|\r\nx", "(") == "(|)\r\nx");
    CHECK(typed("(|)", "[") == "([|])");
    // Something is in the way.
    CHECK(typed("|x", "(") == "(|x");
    CHECK(typed("|;", "\"") == "\"|;");
    // In strings and comments; also in code after them.
    CHECK(typed("// |", "(\"") == "// (\"|");
    CHECK(typed("/* a\n|\n*/", "(") == "/* a\n(|\n*/");
    CHECK(typed("\"a |\"", "(") == "\"a (|\"");
    CHECK(typed("\"a\" |", "(") == "\"a\" (|)");
    CHECK(typed("/* a */|", "(") == "/* a */(|)");
    // Apostrophes, separators, and quotes in rows.
    CHECK(typed("|", "1'000") == "1'000|");
    CHECK(typed("|", "\"\"\"") == "\"\"\"|");
    CHECK(typed("|", "\"a\\\"b\"") == "\"a\\\"b\"|");
    CHECK(typed("|", "{\"a\\\"b\"", "a.json") == "{\"a\\\"b\"|}");
}

TEST_CASE("typing: only closing ones that were added are stepped over")
{
    CHECK(typed("f(|)", ")") == "f()|)");
    CHECK(typed("|", "f(()") == "f(()|)");
    CHECK(typed("|", "f((x") == "f((x|))");
    CHECK(typed("|", "f((x))") == "f((x))|");
    Typist t("|");
    t.type("(");
    t.state.moveLineStart(false);
    t.type("ab");
    t.state.moveLineEnd(false);
    t.state.moveLeft(false);
    CHECK(t.type(")").shown() == "ab()|"); // it went along
}

TEST_CASE("typing: what's typed with its pairs is one undo step")
{
    Typist t("|");
    t.type("f(a[1])");
    CHECK(textOf(t.buffer) == "f(a[1])");
    t.state.undo();
    CHECK(t.shown() == "|");
    t.state.redo();
    CHECK(textOf(t.buffer) == "f(a[1])");
}

TEST_CASE("typing: backspace in an empty pair takes both")
{
    CHECK(typed("|", "f(\b") == "f|");
    CHECK(typed("f(|)", "\b") == "f|");
    CHECK(typed("|", "\"\b") == "|");
    CHECK(typed("\"a\"|\"b\"", "\b") == "\"a|\"b\""); // the ends of two strings
    CHECK(typed("(|]", "\b") == "|]");
    CHECK(typed("(|)[|]", "\b") == "|"); // two carets in one place become one
    CHECK(typed("(|) [|]", "\b") == "| |");
}

TEST_CASE("typing: a selection goes between the two")
{
    CHECK(typed("a «b c» d", "(") == "a («b c») d");
    CHECK(typed("a «b c» d", "(\"") == "a (\"«b c»\") d");
    CHECK(typed("a «b c» d", ")") == "a )| d");
    CHECK(typed("a «b c» d", "x") == "a x| d");
}

TEST_CASE("typing: with the setting off, or without a language")
{
    Typist t("«a» ");
    t.closePairs = false;
    CHECK(t.type("(").shown() == "(| ");
    CHECK(t.type("\b").shown() == "| ");
    CHECK(typed("|", "f(", "a.txt") == "f(|");
    CHECK(typed("(|)", "\b", "a.txt") == "|)");
    CHECK(typed("  {|", "\n", "a.txt") == "  {\n  |");
}

TEST_CASE("typing: several cursors")
{
    CHECK(typed("| \n| ", "f(1)") == "f(1)| \nf(1)| ");
    // Where one can step over it, and the other can't.
    Typist t("|\n;");
    t.type("(");
    t.state.addCursor(4);
    CHECK(t.type(")").shown() == "()|\n;)|");
}

TEST_CASE("enter: by brackets")
{
    CHECK(typed("f() {|", "\n") == "f() {\n    |");
    CHECK(typed("  f() {|}", "\n") == "  f() {\n      |\n  }");
    CHECK(typed("  f() { | }", "\n") == "  f() { \n      |\n  }");
    CHECK(typed("    a;|", "\n") == "    a;\n    |");
    CHECK(typed("    a; |b;", "\n") == "    a; \n    |b;");
    CHECK(typed("  |  a;", "\n") == "  \n  |  a;");
    CHECK(typed("|", "f(a,\nb);\nc;") == "f(a,\n    b);\nc;|");
    CHECK(typed("|", "if (a &&\nb) {\nc;\n}\nd;", "a.cpp") == "if (a &&\n    b) {\n    c;\n}\nd;|\n}");
    CHECK(typed("    } else {|", "\n") == "    } else {\n        |");
    CHECK(typed("{\n    a;|}", "\n") == "{\n    a;\n|}");
    CHECK(typed("{ // a }|", "\n") == "{ // a }\n    |");
    CHECK(typed("a; // {|", "\n") == "a; // {\n|");
    CHECK(typed("a = \"{\";|", "\n") == "a = \"{\";\n|");
    CHECK(typed("{«a»}", "\n") == "{\n    |\n}");
    CHECK(typed("{|}\n{|}", "\n") == "{\n    |\n}\n{\n    |\n}");
    CHECK(typed("\tf() {|", "\n") == "\tf() {\n\t    |"); // as this file says nothing
    Typist crlf("{|}", "a.cpp", LineEnding::Crlf);
    CHECK(crlf.type("\n").shown() == "{\r\n    |\r\n}");
}

TEST_CASE("a closing bracket that comes first in its line goes back a level")
{
    CHECK(typed("  f() {\n      a;\n      |", "}") == "  f() {\n      a;\n  }|");
    CHECK(typed("{\n|", "}") == "{\n}|");
    CHECK(typed("    |", "}") == "    }|"); // there's no opening one
    CHECK(typed("{\n    // |", "}") == "{\n    // }|");
    CHECK(typed("|", "{\na;\n}") == "{\n    a;\n}|\n}"); // the added one is a line further
}

TEST_CASE("paste: the lines go to their level")
{
    // From the first character on, and as whole lines.
    CHECK(pasted("f() {\n    |\n}", "if (a) {\n            b;\n        }") ==
          "f() {\n    if (a) {\n        b;\n    }|\n}");
    CHECK(pasted("f() {\n|\n}", "        a;\n        b;\n") == "f() {\n    a;\n    b;\n|\n}");
    CHECK(pasted("f() {\n    |c;\n}", "a;\nb;\n") == "f() {\n    a;\n    b;\n    |c;\n}");
    CHECK(pasted("f() {\n|    c;\n}", "a;\nb;\n") == "f() {\n    a;\n    b;\n|    c;\n}");
    CHECK(pasted("{\n    |\n}", "        a;") == "{\n    a;|\n}");
    // Lines that were all in one column stay so.
    CHECK(pasted("{\n    |\n}", "a {\nb;\n}") == "{\n    a {\n    b;\n    }|\n}");
    // A shallower place.
    CHECK(pasted("|", "    f() {\n        a;\n    }\n") == "f() {\n    a;\n}\n|");
    // In the middle of a line.
    CHECK(pasted("    x = |;", "g(\n  a,\n  b)") == "    x = g(\n        a,\n        b)|;");
    CHECK(pasted("    x = |;", "a") == "    x = a|;");
    // What isn't moved: strings that go on, directives, blank lines.
    CHECK(pasted("{\n    |\n}", "a = R\"(x\n  y)\";\n\n#if A\nb;") ==
          "{\n    a = R\"(x\n  y)\";\n\n#if A\n    b;|\n}");
    CHECK(pasted("/*\n   |\n*/", "a\nb") == "/*\n   a\nb|\n*/");
    CHECK(Typist("  |", "a.txt").paste("a\nb").shown() == "  a\nb|");
}

TEST_CASE("paste: labels and directives above don't say where")
{
    CHECK(pasted("class A {\npublic:\n|\n};", "int a;\nint b;") == "class A {\npublic:\n    int a;\n    int b;|\n};");
    CHECK(pasted("{\n    a;\n#endif\n|\n}", "b;\nc;") == "{\n    a;\n#endif\n    b;\n    c;|\n}");
}

TEST_CASE("paste: one undo leaves it as it was copied, the next takes it back")
{
    Typist t("{\n    |\n}");
    t.paste("a {\n  b;\n}");
    CHECK(t.shown() == "{\n    a {\n      b;\n    }|\n}");
    t.state.undo();
    CHECK(t.shown() == "{\n    a {\n  b;\n}|\n}");
    t.state.undo();
    CHECK(t.shown() == "{\n    |\n}");
    t.state.redo();
    t.state.redo();
    CHECK(t.shown() == "{\n    a {\n      b;\n    }|\n}");
}

TEST_CASE("indenting lines")
{
    Typist t("«a\n  b\n\nc\n»d");
    indent(t.state);
    CHECK(textOf(t.buffer) == "    a\n      b\n\n    c\nd");
    outdent(t.state);
    CHECK(textOf(t.buffer) == "a\n  b\n\nc\nd");
    outdent(t.state);
    CHECK(textOf(t.buffer) == "a\nb\n\nc\nd");
    CHECK(typed("a«b»", "\t") == "a   |");
    Typist one("        a|b");
    outdent(one.state);
    CHECK(one.shown() == "    a|b");
    Typist tabs("«\ta\n    b»");
    tabs.buffer.setIndentation({.tabs = true});
    indent(tabs.state);
    CHECK(textOf(tabs.buffer) == "\t\ta\n\t\tb");
}

TEST_CASE("comments: by lines")
{
    Typist t("  «a\n\n    b\n  c»");
    CHECK(textOf(t.comment().buffer) == "  // a\n\n  //   b\n  // c");
    CHECK(textOf(t.comment().buffer) == "  a\n\n    b\n  c");
    CHECK(textOf(Typist("«//a\nb»").comment().buffer) == "// //a\n// b");
    CHECK(Typist("    |a").comment().shown() == "    // |a");
    CHECK(Typist("    a|").comment().shown() == "    // a|");
    CHECK(Typist("    //a|").comment().shown() == "    a|");
    CHECK(Typist("    |").comment().shown() == "    // |");
    CHECK(Typist("a|", "a.txt").comment().shown() == "a|");
}

TEST_CASE("comments: in a language that only has those with an end")
{
    Typist t("  «a\n  b»\n|c");
    t.state.setSelection(2, 7);
    auto language = std::make_shared<Language>();
    language->blockCommentStart = "<!--";
    language->blockCommentEnd = "-->";
    language->states.resize(1);
    t.highlighter.setLexer(std::make_shared<Lexer>(language));
    CHECK(textOf(t.comment().buffer) == "  <!-- a\n  b -->\nc");
    CHECK(textOf(t.comment().buffer) == "  a\n  b\nc");
    t.state.setCursor(0, false);
    t.state.addCursor(8);
    CHECK(textOf(t.comment().buffer) == "  <!-- a -->\n  b\n<!-- c -->");
}

TEST_CASE("typing: whatever is done, undo brings the start back")
{
    std::mt19937 random(7);
    auto below = [&](size_t end) { return std::uniform_int_distribution<size_t>(0, end - 1)(random); };
    const std::string start = "f(a) {\n    \"x\" 'c' // {\n  [é]\n}\n#if a\n\t/* ( */ }\n";
    for (int round = 0; round < 300; ++round)
    {
        Typist t(start);
        for (int step = 0; step < 30; ++step)
        {
            size_t size = t.buffer.text().size();
            auto place = [&] { return t.buffer.previousBoundary(below(size + 1)); };
            switch (below(12))
            {
            case 0: t.state.setCursor(place(), below(2)); break;
            case 1: t.state.addCursor(place()); break;
            case 2: t.paste("  a {\n      b;\n  }\n"); break;
            case 3: indent(t.state); break;
            case 4: outdent(t.state); break;
            case 5: t.comment(); break;
            case 6: t.type("\n"); break;
            case 7: t.type("\b"); break;
            case 8: t.state.growColumns(static_cast<long>(below(7)) - 3, static_cast<long>(below(7)) - 3); break;
            case 9: t.state.selectColumns({below(8), below(20)}, {below(8), below(20)}); break;
            case 10: t.state.pasteColumns(below(2) ? "1\n\n(2" : t.state.selectedText()); break;
            default: t.type(std::string(1, "(){}[]\"'/*x;"[below(12)]));
            }
            checkCursors(t.state);
        }
        std::string end = textOf(t.buffer);
        while (t.state.undo())
        {
        }
        REQUIRE(textOf(t.buffer) == start);
        while (t.state.redo())
        {
        }
        REQUIRE(textOf(t.buffer) == end);
    }
}
