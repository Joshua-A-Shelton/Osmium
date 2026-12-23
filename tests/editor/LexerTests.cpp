#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/Json.h"
#include "editor/Lexer.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

using namespace osmium;
using namespace osmium::editor;

namespace {

std::shared_ptr<const Language> languageFrom(std::string_view file)
{
    auto language = std::make_shared<Language>();
    std::vector<std::string> problems = readLanguage(Json::parse(file).value(), *language);
    CHECK_MESSAGE(problems.empty(), problems.front());
    return language;
}

std::shared_ptr<const Language> builtIn(std::string_view name)
{
    return languageFrom(std::ranges::find(builtInLanguages, name, &BuiltInLanguage::name)->file);
}

// The text with its parts marked, but plain ones: "<k:int> x = <n:1>;". The
// letters are c, k, t, f, s, e, n and d, as TextKind has them.
std::string marked(Lexer& lexer, std::string_view text, Lexer::State state = Lexer::start)
{
    constexpr std::string_view letters = " cktfsend";
    std::string all;
    for (size_t start = 0; start <= text.size();)
    {
        size_t end = std::min(text.find('\n', start), text.size());
        std::string_view line = text.substr(start, end - start);
        std::vector<Lexer::Token> tokens;
        state = lexer.read(line, state, &tokens);
        size_t at = 0;
        for (const Lexer::Token& token : tokens)
        {
            std::string part(line.substr(at, token.end - at));
            all += token.kind == TextKind::Plain ? part
                                                 : std::string("<") + letters[static_cast<size_t>(token.kind)] + ":" + part + ">";
            at = token.end;
        }
        CHECK(at == line.size());
        all += end < text.size() ? "\n" : "";
        start = end + 1;
    }
    return all;
}

std::string cpp(std::string_view text)
{
    static Lexer lexer(builtIn("cpp"));
    return marked(lexer, text);
}

std::string cSharp(std::string_view text)
{
    static Lexer lexer(builtIn("csharp"));
    return marked(lexer, text);
}

} // namespace

TEST_CASE("lexer: C++ words, numbers and functions")
{
    CHECK(cpp("int main() { return x; }") == "<t:int> <f:main>() { <k:return> x; }");
    CHECK(cpp("if (a) b (c);") == "<k:if> (a) <f:b> (c);");
    CHECK(cpp("get<int>(t) < std::max<T, 4>(a)") == "<f:get><<t:int>>(t) < std::<f:max><T, <n:4>>(a)");
    CHECK(cpp("a < b && c > (d)") == "a < b && c > (d)");
    CHECK(cpp("x1 = 0xFFu + 1'000.5e-3f - .5;") == "x1 = <n:0xFFu> + <n:1'000.5e-3f> - <n:.5>;");
    CHECK(cpp("interned printer größe(1)") == "interned printer <f:größe>(<n:1>)");
}

TEST_CASE("lexer: C++ comments and strings")
{
    CHECK(cpp("a // b \"c\"\nd") == "a <c:// b \"c\">\nd");
    CHECK(cpp("a // b \\\nc\nd") == "a <c:// b \\>\n<c:c>\nd");
    CHECK(cpp("a /* b\n\nc */ d") == "a <c:/* b>\n\n<c:c */> d");
    CHECK(cpp("/**/ a /*/ b */") == "<c:/**/> a <c:/*/ b */>");
    CHECK(cpp(R"(f("a\n\"b\x1Fg", u8"c") + 'd' + '\'')") ==
          R"(<f:f>(<s:"a><e:\n\"><s:b><e:\x1F><s:g">, <s:u8"c">) + <s:'d'> + <s:'><e:\'><s:'>)");
    CHECK(cpp("\"open\nint") == "<s:\"open>\n<t:int>"); // while it's being typed
    CHECK(cpp("\"open\\\nint\" a") == "<s:\"open><e:\\>\n<s:int\"> a");
    CHECK(cpp("R\"x(a)\" \\n\nb)x\" c R\"(d)\"") == "<s:R\"x(a)\" \\n>\n<s:b)x\"> c <s:R\"(d)\">");
    CHECK(cpp("a // é \"\xFF\nint") == "a <c:// é \"\xFF>\n<t:int>");
}

TEST_CASE("lexer: C++ directives")
{
    CHECK(cpp("#include <vector> // a\nint") == "<d:#include> <s:<vector>> <c:// a>\n<t:int>");
    CHECK(cpp("  # include \"a.h\"") == "<d:  # include> <s:\"a.h\">");
    CHECK(cpp("#if defined(A) && B > 1\nx") == "<d:#if> <d:defined>(A) && B > <n:1>\nx");
    CHECK(cpp("#define A(x) \\\n  \"x\" \\\n  int\n#x") ==
          "<d:#define> <f:A>(x) \\\n  <s:\"x\"> \\\n  <t:int>\n<d:#x>");
    CHECK(cpp("#define A /* b\n c */ defined\ndefined") == "<d:#define> A <c:/* b>\n<c: c */> <d:defined>\ndefined");
    CHECK(cpp("a # b") == "a # b");
}

TEST_CASE("lexer: C#")
{
    CHECK(cSharp("public async Task<int> Run(string s) => await F<T>(s);") ==
          "<k:public> <k:async> Task<<t:int>> <f:Run>(<t:string> s) => <k:await> <f:F><T>(s);");
    CHECK(cSharp("1..5 x[1].ToString() 1_000.5m 0xFF_FFul") ==
          "<n:1>.<n:.5> x[<n:1>].<f:ToString>() <n:1_000.5m> <n:0xFF_FFul>");
    CHECK(cSharp("@class @if") == "@class @if");
    CHECK(cSharp("#region It's \"here\nint") == "<d:#region> It's \"here\n<t:int>");
    CHECK(cSharp("#if DEBUG // a") == "<d:#if> DEBUG <c:// a>");
    CHECK(cSharp("'a' '\\u0041' \"b\\n\"u8;") == "<s:'a'> <s:'><e:\\u0041><s:'> <s:\"b><e:\\n><s:\"u8>;");
}

TEST_CASE("lexer: C# strings with code in them")
{
    CHECK(cSharp("$\"a{{b}} {x + \"c\" + F($\"{1}\")} d\" int") ==
          "<s:$\"a><e:{{><s:b><e:}}><s: ><e:{>x + <s:\"c\"> + <f:F>(<s:$\"><e:{><n:1><e:}><s:\">)<e:}><s: d\"> <t:int>");
    CHECK(cSharp("$\"{new { a = 1 }}\" int") == "<s:$\"><e:{><k:new> { a = <n:1> }<e:}><s:\"> <t:int>");
    CHECK(cSharp("$\"{x\nint") == "<s:$\"><e:{>x\n<t:int>"); // while it's being typed
    CHECK(cSharp("@\"a\\\"\"\nb\" int") == "<s:@\"a\\><e:\"\">\n<s:b\"> <t:int>");
    CHECK(cSharp("$@\"a {\nx } b\" int") == "<s:$@\"a ><e:{>\nx <e:}><s: b\"> <t:int>");
    CHECK(cSharp("\"\"\"\na \"\" b\n\"\"\" int") == "<s:\"\"\">\n<s:a \"\" b>\n<s:\"\"\"> <t:int>");
    CHECK(cSharp("\"\"\"\"a\"\"\"b\"\"\"\" int") == "<s:\"\"\"\"a\"\"\"b\"\"\"\"> <t:int>");
    CHECK(cSharp("$\"\"\"a {x} b\"\"\" int") == "<s:$\"\"\"a ><e:{>x<e:}><s: b\"\"\"> <t:int>");
    CHECK(cSharp("$$\"\"\"{a} {{x}}\"\"\" \"\" int") == "<s:$$\"\"\"{a} ><e:{{>x<e:}}><s:\"\"\"> <s:\"\"> <t:int>");
}

TEST_CASE("lexer: JSON")
{
    Lexer lexer(builtIn("json"));
    CHECK(marked(lexer, "{ \"a\\\"\": [\"b\", -1.5e+3, true], // c\n\"d") ==
          "{ <t:\"a\\\"\">: [<s:\"b\">, <n:-1.5e+3>, <k:true>], <c:// c>\n<s:\"d>");
}

TEST_CASE("lexer: states")
{
    Lexer lexer(builtIn("cpp"));
    Lexer::State comment = lexer.read("a /* b", Lexer::start, nullptr);
    CHECK(comment != Lexer::start);
    CHECK(lexer.read("c", comment, nullptr) == comment);
    CHECK(lexer.read("*/ d /*", comment, nullptr) == comment); // the same number for the same state
    CHECK(lexer.read("*/", comment, nullptr) == Lexer::start);
    // What ends it is part of the state.
    Lexer::State x = lexer.read("R\"x(", Lexer::start, nullptr);
    CHECK(lexer.read("R\"y(", Lexer::start, nullptr) != x);
    CHECK(lexer.read(")x\"", x, nullptr) == Lexer::start);
    // Another one's states mean the same.
    CHECK(lexer.another()->read("/*", Lexer::start, nullptr) == comment);
    CHECK(lexer.isLike(*lexer.another()));
    CHECK(!lexer.isLike(Lexer(builtIn("cpp"))));
    // The end of a very long line isn't looked at.
    std::vector<Lexer::Token> tokens;
    CHECK(lexer.read(std::string(Lexer::longestLine, ' ') + "/*", Lexer::start, &tokens) == Lexer::start);
    CHECK(tokens == std::vector<Lexer::Token>{{Lexer::longestLine, TextKind::Plain}});
}

TEST_CASE("lexer: rules that lead nowhere")
{
    Lexer lexer(languageFrom(R"({"states": {
        "main": [{"match": "x*", "push": "a"}, {"match": "\\d", "color": "number"}],
        "a": [{"match": "", "pop": true}]
    }})"));
    CHECK(marked(lexer, "ab1") == "ab1"); // it ends, that is
    Lexer deep(languageFrom(R"x({"states": {"main": [{"match": "\\(", "push": "main"}, {"match": "\\)", "pop": true}]}})x"));
    Lexer::State state = deep.read(std::string(5000, '('), Lexer::start, nullptr);
    CHECK(state != Lexer::start);
    CHECK(deep.read(std::string(5000, ')'), state, nullptr) == Lexer::start);
}
