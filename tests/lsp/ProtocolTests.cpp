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
