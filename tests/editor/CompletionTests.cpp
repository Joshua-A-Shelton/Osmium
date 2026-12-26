#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "TextHelpers.h"
#include "editor/Completion.h"
#include "editor/Languages.h"
#include "editor/Typing.h"

#include <map>

using namespace osmium;
using namespace osmium::editor;
using namespace osmium::editor::testing;

namespace {

Suggestion function(std::string name, bool hasParameters = true)
{
    Suggestion result;
    result.name = result.filter = name;
    result.kind = TextKind::Function;
    result.parameters = hasParameters ? "(int x)" : "()";
    result.text = name + "()";
    result.brackets = name.size();
    result.cursor = name.size() + (hasParameters ? 1 : 2);
    return result;
}

Suggestion word(std::string name)
{
    Suggestion result;
    result.name = result.filter = result.text = name;
    result.cursor = result.brackets = name.size();
    return result;
}

// A C++ file with a cursor at the "|"s of its text, the last one the main one.
struct Setup
{
    Languages languages;
    Buffer buffer;
    TextState state;
    Highlighter highlighter;
    std::map<uint64_t, std::function<void(std::vector<Suggestion>)>> asked; // and not answered or cancelled
    uint64_t lastQuestion = 0;
    bool hasServer = true;
    std::string told;
    Completion completion{{
        .ask = [this](const Buffer&, size_t, std::function<void(std::vector<Suggestion>)> answer) -> uint64_t {
            if (!hasServer)
            {
                return 0;
            }
            asked[++lastQuestion] = std::move(answer);
            return lastQuestion;
        },
        .cancel = [this](uint64_t question) { asked.erase(question); },
        .starters = [](const Buffer&) { return std::string(".<>:\"/"); },
        .changed = [] {},
        .tell = [this](const std::string& message) { told += message; },
    }};

    explicit Setup(std::string_view marked) : buffer(makeBuffer("")), state(buffer), highlighter(buffer)
    {
        std::string text;
        std::vector<size_t> places;
        for (char c : marked)
        {
            c == '|' ? places.push_back(text.size()) : void(text += c);
        }
        state.type(text);
        highlighter.setLexer(std::make_shared<Lexer>(languages.languageFor("x.cpp")));
        state.setCursor(places[0], false);
        for (size_t i = 1; i < places.size(); ++i)
        {
            state.addCursor(places[i]);
        }
        completion.setText(&state, &highlighter);
    }
    void type(std::string_view text)
    {
        for (char c : text)
        {
            typeText(state, highlighter, std::string(1, c), true);
            completion.typed();
            completion.update();
        }
    }
    void answer(std::vector<Suggestion> suggestions)
    {
        REQUIRE(asked.size() == 1);
        auto answer = std::move(asked.begin()->second);
        asked.clear();
        answer(std::move(suggestions));
    }
    std::string rows()
    {
        std::string out;
        for (size_t i = 0; i < completion.rowCount(); ++i)
        {
            out += (i == completion.selected() ? "*" : " ") + completion.row(i).name;
        }
        return out;
    }
    // The text with a "|" at each cursor.
    std::string text()
    {
        std::string out = textOf(buffer);
        for (size_t i = state.cursors().size(); i-- > 0;)
        {
            out.insert(state.cursors()[i].head, "|");
        }
        return out;
    }
};

} // namespace

TEST_CASE("completion: opens while typing, and follows the word")
{
    Setup s("int x = |;");
    s.type("g");
    CHECK_FALSE(s.completion.isOpen());
    s.answer({function("grow"), word("gap"), word("size")});
    CHECK(s.rows() == "*grow gap");
    // Until there's an answer to the next letter, what fits of the last one.
    s.type("a");
    CHECK(s.rows() == "*gap");
    s.answer({word("gap"), word("game")});
    CHECK(s.rows() == "*gap game");
    s.state.deleteBackward();
    s.completion.update();
    CHECK(s.rows() == "*gap game");
    s.state.deleteBackward(); // the last letter
    s.completion.update();
    CHECK_FALSE(s.completion.isOpen());
    CHECK(s.asked.empty());
}

TEST_CASE("completion: where it opens by itself")
{
    auto asks = [](std::string_view text, std::string_view typed) {
        Setup s(text);
        s.type(typed);
        return !s.asked.empty();
    };
    CHECK(asks("|", "a"));
    CHECK(asks("a|", "."));
    CHECK(asks("a-|", ">"));
    CHECK(asks("a:|", ":"));
    CHECK_FALSE(asks("a |", ">"));
    CHECK_FALSE(asks("a|", ":"));
    CHECK_FALSE(asks("a.|", "."));
    CHECK_FALSE(asks("1|", "."));
    CHECK_FALSE(asks("|", "1"));
    CHECK_FALSE(asks("|", "1a"));
    CHECK_FALSE(asks("a|", " "));
    CHECK_FALSE(asks("// |", "a"));
    CHECK_FALSE(asks("\"|\"", "a"));
    CHECK_FALSE(asks("/* |", "a"));
    // The names of files to include.
    CHECK(asks("#include |", "<"));
    CHECK(asks("#include <|>", "v"));
    CHECK(asks("  # include \"a/|", "b"));
    CHECK(asks("#include \"a|", "/"));
    CHECK_FALSE(asks("#include <a>|", " "));
    CHECK_FALSE(asks("|", "\""));
}

TEST_CASE("completion: closes")
{
    Setup s("int x = | + 1;");
    s.type("g");
    s.answer({word("gap")});
    REQUIRE(s.completion.isOpen());
    s.type("+");
    CHECK_FALSE(s.completion.isOpen());
    s.type("g");
    s.answer({word("gap")});
    s.state.setCursor(0, false);
    s.completion.update();
    CHECK_FALSE(s.completion.isOpen());

    // An answer that's too late.
    s.state.setCursor(8, false);
    s.type("s");
    auto late = s.asked.begin()->second;
    s.completion.close();
    late({word("size")});
    CHECK_FALSE(s.completion.isOpen());
}

TEST_CASE("completion: a finished word")
{
    Setup s("|");
    s.type("els");
    s.answer({word("else")});
    CHECK(s.completion.isOpen());
    s.type("e");
    CHECK_FALSE(s.completion.isOpen());
    s.answer({word("else")});
    CHECK_FALSE(s.completion.isOpen()); // so Enter makes a new line
}

TEST_CASE("completion: asked for")
{
    Setup s("// ab|c");
    s.completion.request();
    s.answer({word("ab"), word("abacus")});
    CHECK(s.rows() == "*ab abacus"); // even a finished word, and in a comment
    s.type("a");
    CHECK(s.rows() == "*abacus");
    s.completion.close();
    CHECK(s.told.empty());
    s.completion.request();
    s.answer({});
    CHECK(s.told == "No suggestions");
    s.told.clear();
    s.hasServer = false;
    s.completion.request();
    CHECK(s.told == "No suggestions");
    // While typing nothing is said.
    s.hasServer = true;
    s.told.clear();
    s.state.setCursor(0, false);
    s.type("x");
    s.answer({});
    CHECK(s.told.empty());
}

TEST_CASE("completion: selecting")
{
    Setup s("|");
    s.type("a");
    s.answer({word("a1"), word("a2"), word("a3"), word("a4")});
    s.completion.moveSelection(-1);
    CHECK(s.completion.selected() == 3);
    s.completion.moveSelection(1);
    CHECK(s.completion.selected() == 0);
    s.completion.moveSelection(10);
    CHECK(s.completion.selected() == 3);
    s.completion.moveSelection(-10);
    CHECK(s.completion.selected() == 0);
    // The same one stays selected when there's a new answer.
    s.completion.select(2);
    s.completion.request();
    s.answer({word("a1"), word("a3")});
    CHECK(s.rows() == "*a1 a3"); // but this began anew
    s.completion.select(1);
    s.state.type("3");
    s.completion.typed();
    CHECK(s.rows() == "*a3");
}

TEST_CASE("completion: accepting")
{
    Setup s("x = gr|owth;");
    s.completion.request();
    s.answer({function("grow")});
    s.completion.accept(false);
    CHECK(s.text() == "x = grow(|)owth;");
    CHECK_FALSE(s.completion.isOpen());
    s.type(")"); // over the one that's there
    CHECK(s.text() == "x = grow()|owth;");
    s.state.undo();
    CHECK(textOf(s.buffer) == "x = growth;");

    s.state.setCursor(6, false);
    s.completion.request();
    s.answer({function("grow", false)});
    s.completion.accept(true);
    CHECK(s.text() == "x = grow()|;");
}

TEST_CASE("completion: brackets that are there already")
{
    Setup s("gr|(1);");
    s.completion.request();
    s.answer({function("grow")});
    s.completion.accept(false);
    CHECK(s.text() == "grow|(1);");
    Setup include("#include <ve|>");
    include.completion.request();
    Suggestion vector = word("vector>");
    include.answer({vector});
    include.completion.accept(false);
    CHECK(include.text() == "#include <vector>|");
}

TEST_CASE("completion: an #include, and one undo for both")
{
    Setup s("\nx = ve|;");
    Suggestion vector = word("vector");
    vector.text = "vector<>";
    vector.brackets = 6;
    vector.cursor = 7;
    vector.others = {{0, 0, "#include <vector>\n"}};
    s.completion.request();
    s.answer({vector});
    s.completion.accept(false);
    CHECK(s.text() == "#include <vector>\n\nx = vector<|>;");
    s.type("int");
    s.completion.close();
    s.type(">");
    CHECK(s.text() == "#include <vector>\n\nx = vector<int>|;");
    s.state.undo();
    s.state.undo();
    CHECK(s.text() == "\nx = ve|;");
}

TEST_CASE("completion: several cursors")
{
    Setup s("gr| xx| gr|");
    s.completion.request();
    s.answer({function("grow")});
    s.completion.accept(false);
    CHECK(s.text() == "grow(|) xx| grow(|)");
    s.state.undo();
    CHECK(s.text() == "gr| xx| gr|");
}
