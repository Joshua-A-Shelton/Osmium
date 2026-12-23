#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/Json.h"

#include <string>

using osmium::Json;
using osmium::Result;

namespace {

Json parsed(std::string_view text)
{
    Result<Json> result = Json::parse(text);
    INFO(text);
    if (!result)
    {
        FAIL_CHECK(result.error().message);
        return {};
    }
    return *result;
}

std::string errorOf(std::string_view text)
{
    Result<Json> result = Json::parse(text);
    return result ? "no error" : result.error().message;
}

} // namespace

TEST_CASE("json: every kind of value")
{
    Json json = parsed(R"({"a": [1, -2.5e2, 0, true, false, null], "b": {"c": "text"}, "empty": [], "none": {}})");
    const Json::Array& a = *json.find("a")->array();
    REQUIRE(a.size() == 6);
    CHECK(*a[0].number() == 1);
    CHECK(*a[1].number() == -250);
    CHECK(*a[2].number() == 0);
    CHECK(*a[3].boolean());
    CHECK(!*a[4].boolean());
    CHECK(a[5].isNull());
    CHECK(*json.find("b")->find("c")->string() == "text");
    CHECK(json.find("empty")->array()->empty());
    CHECK(json.find("none")->object()->empty());
    // Asking for something else gives null, not a crash.
    CHECK(json.find("missing") == nullptr);
    CHECK(json.array() == nullptr);
    CHECK(a[0].string() == nullptr);
    CHECK(a[0].find("x") == nullptr);
    CHECK(*parsed(R"({"x": 1, "x": 2})").find("x")->number() == 2);
}

TEST_CASE("json: comments, trailing commas and a byte order mark")
{
    Json json = parsed("\xEF\xBB\xBF// first\n[1, /* two\nlines */ 2, // last\n]\n// end");
    REQUIRE(json.array()->size() == 2);
    CHECK((*json.array())[1].line() == 3);
    CHECK(parsed("{\"a\": 1,}").object()->size() == 1);
    CHECK(*parsed("\"// not a comment\"").string() == "// not a comment");
}

TEST_CASE("json: escapes in strings")
{
    CHECK(*parsed(R"("\"\\\/\b\f\n\r\t")").string() == "\"\\/\b\f\n\r\t");
    CHECK(*parsed(R"("\u0041\u00e9\u20AC")").string() == "Aé€");
    CHECK(*parsed(R"("\ud83d\ude00")").string() == "😀");
    CHECK(*parsed(R"("\ud83dx")").string() == "\uFFFDx"); // half a pair
    CHECK(*parsed(R"("\ud83d\u0041")").string() == "\uFFFDA");
    CHECK(*parsed("\"é😀\"").string() == "é😀"); // as they are
}

TEST_CASE("json: errors say where")
{
    CHECK(errorOf("[1 2]") == "line 1, column 4: expected ',' or ']'");
    CHECK(errorOf("{\n  \"a\": 1\n  \"b\": 2\n}") == "line 3, column 3: expected ',' or '}'");
    CHECK(errorOf("{a: 1}") == "line 1, column 2: expected a name in quotes");
    CHECK(errorOf("{\"a\" 1}") == "line 1, column 6: expected ':'");
    CHECK(errorOf("[1] x") == "line 1, column 5: expected the end of the file");
    CHECK(errorOf("\"abc\n\"") == "line 1, column 5: this string never ends");
    CHECK(errorOf("[1, /* x") == "line 1, column 5: this comment never ends");
    for (const char* bad : {"", "[", "{", "[,]", "{,}", "[1,,2]", "nul", "tru", "01", "1.", ".5", "+1", "-", "1e", "inf",
                            "nan", "1e999", "\"", "\"\\", "\"\\x\"", "\"\\u12\"", "\"\\u12g4\"", "\"\t\"", "'a'", "/", "]"})
    {
        INFO(bad);
        CHECK(!Json::parse(bad));
    }
}

TEST_CASE("json: deep nesting is refused, not a crash")
{
    CHECK(Json::parse(std::string(200, '[') + std::string(200, ']')));
    CHECK(!Json::parse(std::string(100000, '[')));
    CHECK(!Json::parse(std::string(100000, '[') + std::string(100000, ']')));
}

TEST_CASE("json: a text cut short anywhere, or with a byte changed, never crashes")
{
    std::string text = "{\"a\": [1.5e3, \"\\ud83d\\ude00\\n\", null, /* c */ {\"b\": true,},], // d\n}";
    parsed(text);
    for (size_t length = 0; length < text.size(); ++length)
    {
        // A copy of just that length, so the sanitizer sees any read past it.
        std::vector<char> cut(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length));
        CHECK(!Json::parse(std::string_view(cut.data(), cut.size())));
        for (char c : {'\0', '"', '\\', '{', ']', ',', '/', '9', '\xFF'})
        {
            std::string changed = text;
            changed[length] = c;
            (void)Json::parse(changed);
        }
    }
}

TEST_CASE("json: what's written is read as the same")
{
    Json json(Json::Object{
        {"name", Json("tab\t \"quoted\" back\\slash é\n")},
        {"numbers", Json(Json::Array{Json(1.0), Json(-0.25), Json(1e300)})},
        {"nested", Json(Json::Object{{"on", Json(true)}, {"off", Json(false)}, {"nothing", Json()}})},
        {"empty", Json(Json::Array{})},
    });
    for (bool lines : {true, false})
    {
        std::string text = json.write(lines);
        CHECK((text.find('\n') != std::string::npos) == lines);
        Result<Json> read = Json::parse(text);
        REQUIRE(read);
        CHECK(*read->find("name")->string() == "tab\t \"quoted\" back\\slash é\n");
        CHECK(*(*read->find("numbers")->array())[1].number() == -0.25);
        CHECK(*(*read->find("numbers")->array())[2].number() == 1e300);
        CHECK(*read->find("nested")->find("on")->boolean());
        CHECK(read->find("nested")->find("nothing")->isNull());
        CHECK(read->find("empty")->array()->empty());
        CHECK(read->write(lines) == text);
    }
}
