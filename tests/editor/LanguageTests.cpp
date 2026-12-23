#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "editor/Languages.h"
#include "editor/UserFiles.h"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace osmium;
using namespace osmium::editor;

namespace {

using Problems = std::vector<std::string>;

struct Folder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-language-test";
    Folder()
    {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path / "languages");
    }
    ~Folder()
    {
        std::filesystem::remove_all(path);
    }
    void write(std::string_view name, std::string_view contents) const
    {
        std::array<std::string_view, 1> pieces = {contents};
        REQUIRE(writeFile(path / "languages" / name, pieces));
    }
};

Problems problemsOf(std::string_view file)
{
    Language language;
    return readLanguage(Json::parse(file).value(), language);
}

TextKind firstKind(Languages& languages, std::string_view file, std::string_view text)
{
    std::shared_ptr<Lexer> lexer = languages.lexerFor(std::filesystem::path(file));
    std::vector<Lexer::Token> tokens;
    if (lexer)
    {
        lexer->read(text, Lexer::start, &tokens);
    }
    return tokens.empty() ? TextKind::Plain : tokens.front().kind;
}

} // namespace

TEST_CASE("language: patterns for names")
{
    CHECK(fitsPattern("a.cpp", "*.cpp"));
    CHECK(fitsPattern("A.CPP", "*.cpp"));
    CHECK(fitsPattern("a.cpp.cpp", "*.cpp"));
    CHECK(!fitsPattern("a.cpp.txt", "*.cpp"));
    CHECK(!fitsPattern("a.c", "*.cpp"));
    CHECK(fitsPattern("CMakeLists.txt", "CMakeLists.txt"));
    CHECK(fitsPattern("a-b-c", "a*b*c*"));
    CHECK(!fitsPattern("", "a"));
}

TEST_CASE("language: the built-in ones, and what a new one starts as, have no mistakes")
{
    for (const BuiltInLanguage& language : builtInLanguages)
    {
        INFO(language.name);
        CHECK(problemsOf(language.file) == Problems{});
        CHECK(problemsOf(std::string(languageFileHelp) + std::string(language.file)) == Problems{});
    }
    CHECK(problemsOf(newLanguageFile("*.a\"b")) == Problems{});
}

TEST_CASE("language: mistakes")
{
    CHECK(problemsOf("[]") == Problems{"line 1: expected a language, in { }"});
    CHECK(problemsOf("{}") == Problems{"line 1: \"states\" must have a state called \"main\""});
    CHECK(problemsOf(R"({
        "file": [],
        "files": "*.a",
        "states": {
            "main": [
                { "match": "a(" },
                { "color": "text" },
                { "match": "a", "color": "red" },
                { "match": "a", "push": "b", "pop": 1, "x": 1 },
                { "match": "a", "words": { "keyword": "a" }, "before": [] },
                { "include": "main" },
                { "include": "b" }
            ],
            "c": { "end": "", "x": 1, "rules": {} }
        }
    })") == Problems{
                "line 2: there's nothing called \"file\" in a language",
                "line 3: \"files\" must be a list, such as [\"*.cpp\"]",
                "line 14: \"end\" must be the text that ends the state",
                "line 14: there's nothing called \"x\" in a state",
                "line 14: rules must be a list, in [ ]",
                "line 6: \"a(\" isn't valid: a ( isn't closed",
                "line 7: a rule needs a \"match\", or an \"include\"",
                "line 8: there's no color for text called \"red\"",
                "line 9: \"push\" must be the name of a state",
                "line 9: \"pop\" must be true or false",
                "line 9: there's nothing called \"x\" in a rule",
                "line 10: \"keyword\" must be a list of words, in [ ]",
                "line 10: \"before\" must be a list of colors, in { }",
                "line 11: \"main\" includes itself",
                "line 12: there's no state called \"b\"",
            });
    CHECK(problemsOf(R"({"states": {"main": {"end": "x"}}})") == Problems{"line 1: the state \"main\" can't end"});
}

TEST_CASE("language: comments and pairs")
{
    Language language;
    auto read = [&](std::string_view marks) {
        language = {};
        return readLanguage(Json::parse("{\"states\": {\"main\": []}, " + std::string(marks) + "}").value(), language);
    };
    CHECK(read(R"("comment": {"block": ["<!--", "-->"]}, "pairs": ["<>", "''"])") == Problems{});
    CHECK(language.lineComment.empty());
    CHECK(language.blockCommentStart == "<!--");
    CHECK(language.blockCommentEnd == "-->");
    CHECK(language.pairs == std::vector<LanguagePair>{{'<', '>'}, {'\'', '\''}});
    CHECK(!language.pairs[0].isQuote());
    CHECK(language.pairs[1].isQuote());
    for (std::string_view wrong : {R"("//")", R"({"line": ""})", R"({"block": ["/*"]})", R"({"lines": "//"})"})
    {
        CHECK(read("\"comment\": " + std::string(wrong)).size() == 1);
    }
    CHECK(read(R"-("pairs": "()")-").size() == 1);
    CHECK(read(R"("pairs": ["(", "[]", 1])").size() == 2);
    CHECK(language.pairs.size() == 1);
}

TEST_CASE("languages: the user's come first")
{
    Folder folder;
    Languages languages;
    CHECK(firstKind(languages, "a.cpp", "int") == TextKind::Type);
    CHECK(firstKind(languages, "a.txt", "int") == TextKind::Plain);
    CHECK(languages.lexerFor("a.cpp") == languages.lexerFor("b.H"));

    std::string own = R"({"files": ["*.txt", "*.h"], "states": {"main": [{"match": "int", "color": "number"}]}})";
    folder.write("mine.json", own);
    CHECK(languages.load(folder.path / "languages") == Problems{});
    CHECK(firstKind(languages, "a.txt", "int") == TextKind::Number);
    CHECK(firstKind(languages, "a.h", "int") == TextKind::Number);
    CHECK(firstKind(languages, "a.cpp", "int") == TextKind::Type);

    folder.write("mine.json", "{ oops");
    folder.write("cpp.json", own);
    CHECK(languages.load(folder.path / "languages").size() == 1);
    CHECK(firstKind(languages, "a.txt", "int") == TextKind::Number); // the version before, or the other one
    CHECK(firstKind(languages, "a.cpp", "int") == TextKind::Plain);  // that isn't used any more
}

TEST_CASE("languages: a file to edit")
{
    Folder folder;
    UserFiles files(folder.path);
    CHECK(files.loadLanguages() == Problems{});
    Result<std::filesystem::path> made = files.languageFile("x/a.hpp");
    REQUIRE(made);
    CHECK(*made == folder.path / "languages" / "cpp.json");
    CHECK(files.kindOf(*made) == UserFiles::Kind::Languages);
    CHECK(files.languageFile("x/a.toy").value() == folder.path / "languages" / "toy.json");
    CHECK(files.languageFile("Makefile").value() == folder.path / "languages" / "Makefile.json");
    CHECK(files.loadLanguages() == Problems{});
    CHECK(firstKind(files.languages(), "a.cpp", "int") == TextKind::Type);
    CHECK(firstKind(files.languages(), "a.toy", "int") == TextKind::Type);
    CHECK(firstKind(files.languages(), "Makefile", "12") == TextKind::Number);
    CHECK(!UserFiles("").languageFile("a.cpp"));
}
