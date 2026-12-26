#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "lsp/Message.h"
#include "lsp/Protocol.h"

using namespace osmium;
using namespace osmium::lsp;
using buffer::Rope;

TEST_CASE("lsp messages: in pieces of any size")
{
    std::string all = framed("{\"a\":1}") + "Content-Type: x\r\ncontent-length:   2\r\n\r\n{}" + framed("");
    for (size_t piece = 1; piece <= all.size(); ++piece)
    {
        MessageReader reader;
        std::vector<std::string> messages;
        for (size_t i = 0; i < all.size(); i += piece)
        {
            reader.add(std::string_view(all).substr(i, piece));
            while (std::optional<std::string> message = reader.next())
            {
                messages.push_back(*message);
            }
        }
        CHECK(messages == std::vector<std::string>{"{\"a\":1}", "{}", ""});
        CHECK_FALSE(reader.isBroken());
    }
}

TEST_CASE("lsp messages: something else")
{
    for (std::string text : {std::string("Hello\r\n\r\n"), std::string("Content-Length: x\r\n\r\n"),
                             std::string("Content-Length: 99999999999\r\n\r\n"), std::string(5000, 'x')})
    {
        MessageReader reader;
        reader.add(text);
        CHECK_FALSE(reader.next());
        CHECK(reader.isBroken());
        reader.add(framed("{}"));
        CHECK_FALSE(reader.next());
    }
}

TEST_CASE("lsp positions: there and back, in both encodings")
{
    std::string text = "int é = 1;\r\n\n\U0001F600x\ty\nlast é";
    Rope rope(text);
    for (PositionEncoding encoding : {PositionEncoding::Utf8, PositionEncoding::Utf16})
    {
        for (size_t offset = 0; offset <= text.size(); ++offset)
        {
            bool isInside = offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xC0) == 0x80;
            bool isAfterReturn = offset > 0 && text[offset - 1] == '\r';
            if (!isInside && !isAfterReturn)
            {
                CHECK(offsetOf(rope, positionOf(rope, offset, encoding), encoding) == offset);
            }
        }
    }
    CHECK(positionOf(rope, text.find("x\t"), PositionEncoding::Utf8) == Position{2, 4});
    CHECK(positionOf(rope, text.find("x\t"), PositionEncoding::Utf16) == Position{2, 2});
}

TEST_CASE("lsp positions: that aren't there")
{
    Rope rope("ab\r\n\U0001F600\nz");
    CHECK(offsetOf(rope, {0, 99}, PositionEncoding::Utf8) == 2); // before the line's break
    CHECK(offsetOf(rope, {0, SIZE_MAX}, PositionEncoding::Utf16) == 2);
    CHECK(offsetOf(rope, {1, 1}, PositionEncoding::Utf16) == 4); // inside a character
    CHECK(offsetOf(rope, {1, 2}, PositionEncoding::Utf8) == 4);
    CHECK(offsetOf(rope, {9, 0}, PositionEncoding::Utf8) == rope.size());
}

TEST_CASE("lsp uris")
{
#if defined(_WIN32)
    std::filesystem::path path = pathFromText("C:\\my files\\ü#1.cpp");
    CHECK(uriOf(path) == "file:///C:/my%20files/%C3%BC%231.cpp");
    CHECK(pathOf("file:///c%3A/my%20files/%c3%bc%231.cpp") == path);
#else
    std::filesystem::path path = pathFromText("/my files/ü#1%.cpp");
    CHECK(uriOf(path) == "file:///my%20files/%C3%BC%231%25.cpp");
#endif
    CHECK(pathOf(uriOf(path)) == path);
    CHECK(pathOf("untitled:1").empty());
}

TEST_CASE("lsp diagnostics")
{
    Json json = *Json::parse(R"({ "uri": "file:///a.cpp", "version": 7, "diagnostics": [
        { "range": { "start": { "line": 1, "character": 2 }, "end": { "line": 1, "character": 5 } },
          "severity": 2, "message": "unused", "source": "clang", "code": "unused-variable" },
        { "range": { "start": { "line": 3, "character": 4 }, "end": { "line": 1, "character": 0 } },
          "message": "odd", "code": 12 },
        { "message": "nowhere" }
    ] })");
    std::optional<PublishedDiagnostics> published = readDiagnostics(json);
    REQUIRE(published);
    CHECK(published->version == 7);
    REQUIRE(published->diagnostics.size() == 2);
    const Diagnostic& first = published->diagnostics[0];
    CHECK(first.range == Range{{1, 2}, {1, 5}});
    CHECK(first.severity == Severity::Warning);
    CHECK(first.message == "unused");
    CHECK(first.source == "clang");
    CHECK(first.code == "unused-variable");
    const Diagnostic& second = published->diagnostics[1];
    CHECK(second.range == Range{{3, 4}, {3, 4}}); // the end isn't before the start
    CHECK(second.severity == Severity::Error);
    CHECK(second.code == "12");
    CHECK_FALSE(readDiagnostics(*Json::parse(R"({ "uri": "other:1", "diagnostics": [] })")));
}

TEST_CASE("lsp capabilities")
{
    auto read = [](std::string_view text) { return readCapabilities(*Json::parse(text)); };
    CHECK(read("{}").encoding == PositionEncoding::Utf16);
    CHECK_FALSE(read("{}").takesChanges);
    CHECK(read(R"({"capabilities":{"positionEncoding":"utf-8","textDocumentSync":2}})").encoding ==
          PositionEncoding::Utf8);
    CHECK(read(R"({"capabilities":{"textDocumentSync":2}})").takesChanges);
    CHECK(read(R"({"capabilities":{"textDocumentSync":{"change":2}}})").takesChanges);
    CHECK_FALSE(read(R"({"capabilities":{"textDocumentSync":1}})").takesChanges);
}

TEST_CASE("lsp text: only valid UTF-8 is sent")
{
    CHECK(validText("a\xFF\xC3") == "a??");
    CHECK(validText("é\xEF\xBF\xBD") == "é\xEF\xBF\xBD");
}

TEST_CASE("lsp locations")
{
    auto read = [](std::string_view text) { return readLocations(*Json::parse(text)); };
    CHECK(read("null").empty());
    CHECK(read("[]").empty());
#if defined(_WIN32)
    const std::string uri = "\"file:///C:/x/a%2B.h\"";
    const std::filesystem::path file = "C:\\x\\a+.h";
#else
    const std::string uri = "\"file:///x/a%2B.h\"";
    const std::filesystem::path file = "/x/a+.h";
#endif
    const std::string range = R"({ "start": { "line": 1, "character": 2 }, "end": { "line": 1, "character": 5 } })";
    const std::string location = "{ \"uri\": " + uri + ", \"range\": " + range + " }";
    Location expected = {file, {{1, 2}, {1, 5}}};
    CHECK(read(location) == std::vector{expected});
    CHECK(read("[" + location + "," + location + "]").size() == 1); // the same place
    CHECK(read("[{ \"targetUri\": " + uri + ", \"targetRange\": {}, \"targetSelectionRange\": " + range + " }]") ==
          std::vector{expected});
    CHECK(read(R"([{ "uri": "other:x", "range": {} }, 3])").empty());
}

TEST_CASE("lsp hover")
{
    auto read = [](std::string_view text) { return readHover(*Json::parse(text)); };
    CHECK_FALSE(read("null"));
    CHECK_FALSE(read(R"({ "contents": [] })"));
    std::optional<Hover> hover = read(R"({ "contents": { "kind": "markdown", "value": "*x*" },
        "range": { "start": { "line": 1, "character": 2 }, "end": { "line": 1, "character": 5 } } })");
    REQUIRE(hover);
    CHECK(hover->text == "*x*");
    CHECK(hover->range == Range{{1, 2}, {1, 5}});
    CHECK(read(R"({ "contents": [{ "language": "cs", "value": "int x" }, "about it"] })")->text ==
          "```cs\nint x\n```\n\nabout it");
}

TEST_CASE("lsp workspace edits")
{
    auto read = [](std::string_view text) { return readWorkspaceEdit(*Json::parse(text)); };
    CHECK(read("null").empty());
    std::string uri = uriOf(std::filesystem::temp_directory_path() / "a");
    std::string late = R"({ "newText": "z", "range": { "start": { "line": 3, "character": 0 },
                            "end": { "line": 3, "character": 1 } } })";
    std::string early = R"({ "newText": "y", "range": { "start": { "line": 1, "character": 2 },
                             "end": { "line": 1, "character": 5 } } })";
    auto check = [&](const std::vector<FileEdits>& files) {
        REQUIRE(files.size() == 1);
        CHECK(files[0].file == std::filesystem::temp_directory_path() / "a");
        REQUIRE(files[0].edits.size() == 2);
        CHECK(files[0].edits[0].text == "y");
        CHECK(files[0].edits[0].range == Range{{1, 2}, {1, 5}});
        CHECK(files[0].edits[1].text == "z");
    };
    check(read(R"({ "changes": { ")" + uri + "\": [" + late + "," + early + "] } }"));
    check(read(R"({ "documentChanges": [{ "textDocument": { "uri": ")" + uri + "\" }, \"edits\": [" + late + "] }," +
               R"({ "textDocument": { "uri": ")" + uri + "\" }, \"edits\": [" + early + "] }] }"));
}

TEST_CASE("lsp completions")
{
    Completions completions = readCompletions(*Json::parse(R"json({ "isIncomplete": true, "items": [
        { "label": "b", "sortText": "2" },
        { "label": " a()", "sortText": "1", "filterText": "a", "kind": 3, "detail": "int", "insertTextFormat": 2,
          "documentation": { "kind": "plaintext", "value": "About a." }, "insertText": "no",
          "textEdit": { "newText": "a($1)",
                        "range": { "start": { "line": 1, "character": 2 }, "end": { "line": 1, "character": 5 } } },
          "additionalTextEdits": [{ "newText": "#include <a>\n",
                        "range": { "start": { "line": 0, "character": 0 }, "end": { "line": 0, "character": 0 } } }] },
        { "kind": 3 }
    ] })json"));
    CHECK_FALSE(completions.isWhole);
    REQUIRE(completions.items.size() == 2);
    const CompletionItem& a = completions.items[0];
    CHECK(a.label == " a()");
    CHECK(a.filter == "a");
    CHECK(a.type == "int");
    CHECK(a.documentation == "About a.");
    CHECK(a.kind == 3);
    CHECK(a.text == "a($1)");
    CHECK(a.isSnippet);
    CHECK(a.range == Range{{1, 2}, {1, 5}});
    REQUIRE(a.others.size() == 1);
    CHECK(a.others[0].text == "#include <a>\n");
    const CompletionItem& b = completions.items[1];
    CHECK(b.text == "b");
    CHECK(b.filter == "b");
    CHECK_FALSE(b.isSnippet);
    CHECK(readCompletions(*Json::parse(R"([{ "label": "x" }])")).items.size() == 1);
    CHECK(readCompletions(*Json::parse("null")).items.empty());
}

TEST_CASE("lsp capabilities: questions")
{
    auto read = [](std::string_view text) { return readCapabilities(*Json::parse(text)); };
    CHECK_FALSE(read(R"({"capabilities":{"hoverProvider":false}})").hovers);
    ServerCapabilities all = read(R"({"capabilities":{"hoverProvider":{},"definitionProvider":true,
        "declarationProvider":true,"completionProvider":{"triggerCharacters":[".",":"]}}})");
    CHECK(all.hovers);
    CHECK_FALSE(all.renames);
    CHECK(read(R"({"capabilities":{"renameProvider":{"prepareProvider":true}}})").renames);
    CHECK(read(R"({"capabilities":{"referencesProvider":true}})").findsReferences);
    CHECK(read(R"({"capabilities":{"implementationProvider":true}})").findsImplementations);
    CHECK(all.findsDefinitions);
    CHECK(all.findsDeclarations);
    CHECK(all.completes);
    CHECK(all.completionStarters == ".:");
}
