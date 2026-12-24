#include "core/Json.h"

#include "core/Utf8.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>

namespace osmium {

const Json* Json::find(std::string_view key) const
{
    if (const Object* members = object())
    {
        for (const Member& member : std::views::reverse(*members))
        {
            if (member.first == key)
            {
                return &member.second;
            }
        }
    }
    return nullptr;
}

// --- Writing ------------------------------------------------------------------------

namespace {

void appendString(std::string& out, std::string_view text)
{
    out += '"';
    for (char c : text)
    {
        if (c == '"' || c == '\\')
        {
            out += '\\';
            out += c;
        }
        else if (static_cast<unsigned char>(c) < 0x20)
        {
            out += std::format("\\u{:04x}", static_cast<unsigned>(c));
        }
        else
        {
            out += c;
        }
    }
    out += '"';
}

} // namespace

void Json::append(std::string& out, bool lines, size_t depth) const
{
    // What holds nothing but plain values stays on one line.
    auto isPlain = [](const Json& json) { return !json.array() && !json.object(); };
    auto appendAll = [&](char open, char close, const auto& items, bool split, auto appendItem) {
        out += open;
        for (size_t i = 0; i < items.size(); ++i)
        {
            out += i > 0 ? "," : "";
            if (split)
            {
                out += "\n" + std::string(2 * (depth + 1), ' ');
            }
            else if (i > 0)
            {
                out += ' ';
            }
            appendItem(items[i]);
        }
        if (split)
        {
            out += "\n" + std::string(2 * depth, ' ');
        }
        out += close;
    };
    if (const bool* flag = boolean())
    {
        out += *flag ? "true" : "false";
    }
    else if (const double* digits = number())
    {
        std::array<char, 32> buffer;
        // Whole numbers without an exponent, which some programs don't take.
        bool isWhole = std::abs(*digits) < 1e15 && *digits == std::trunc(*digits);
        auto end = isWhole ? std::to_chars(buffer.data(), buffer.data() + buffer.size(), static_cast<int64_t>(*digits)).ptr
                           : std::to_chars(buffer.data(), buffer.data() + buffer.size(), *digits).ptr;
        std::isfinite(*digits) ? out.append(buffer.data(), end) : out.append("null");
    }
    else if (const std::string* text = string())
    {
        appendString(out, *text);
    }
    else if (const Array* items = array())
    {
        appendAll('[', ']', *items, lines && !std::ranges::all_of(*items, isPlain),
                  [&](const Json& item) { item.append(out, lines, depth + 1); });
    }
    else if (const Object* members = object())
    {
        bool split = lines && !std::ranges::all_of(*members, [&](const Member& member) { return isPlain(member.second); });
        appendAll('{', '}', *members, split, [&](const Member& member) {
            appendString(out, member.first);
            out += ": ";
            member.second.append(out, lines, depth + 1);
        });
    }
    else
    {
        out += "null";
    }
}

std::string Json::write(bool lines) const
{
    std::string out;
    append(out, lines, 0);
    return out;
}

// --- Parsing ------------------------------------------------------------------------

// A recursive-descent parser: one function per kind of value. Each returns
// false on failure, after noting the first error and where it was.
class JsonParser
{
public:
    explicit JsonParser(std::string_view source) : text(source)
    {
        if (text.starts_with("\xEF\xBB\xBF"))
        {
            at = 3; // a byte order mark
            lineStart = 3;
        }
    }

    Result<Json> run()
    {
        Json result;
        if (skipBlanks() && parseValue(result, 0) && skipBlanks() && at < text.size())
        {
            failHere("expected the end of the file");
        }
        if (!error.empty())
        {
            return std::unexpected(Error{ErrorCode::InvalidData, std::move(error)});
        }
        return result;
    }

private:
    // Nested deeper than this is an error, rather than a stack overflow.
    static constexpr int maxDepth = 256;

    bool failHere(std::string_view what)
    {
        if (error.empty())
        {
            error = std::format("line {}, column {}: {}", line, at - lineStart + 1, what);
        }
        return false;
    }

    char peek() const
    {
        return at < text.size() ? text[at] : '\0';
    }

    void newline() // `at` is at a '\n'
    {
        ++at;
        ++line;
        lineStart = at;
    }

    // Skips spaces and comments. False only for a comment that never ends.
    bool skipBlanks()
    {
        while (at < text.size())
        {
            char c = text[at];
            std::string_view rest = text.substr(at);
            if (c == '\n')
            {
                newline();
            }
            else if (c == ' ' || c == '\t' || c == '\r')
            {
                ++at;
            }
            else if (rest.starts_with("//"))
            {
                at = std::min(text.find('\n', at), text.size());
            }
            else if (rest.starts_with("/*"))
            {
                size_t end = text.find("*/", at + 2);
                if (end == std::string_view::npos)
                {
                    return failHere("this comment never ends");
                }
                while (at < end)
                {
                    text[at] == '\n' ? newline() : void(++at);
                }
                at = end + 2;
            }
            else
            {
                break;
            }
        }
        return true;
    }

    bool parseValue(Json& out, int depth)
    {
        out.startLine = line;
        if (depth > maxDepth)
        {
            return failHere("nested too deeply");
        }
        switch (peek())
        {
        case '{': return parseObject(out, depth);
        case '[': return parseArray(out, depth);
        case '"': return parseString(out.value.emplace<std::string>());
        case 't': out.value = true; return parseWord("true");
        case 'f': out.value = false; return parseWord("false");
        case 'n': out.value = std::monostate{}; return parseWord("null");
        default: return parseNumber(out);
        }
    }

    bool parseWord(std::string_view word)
    {
        if (!text.substr(at).starts_with(word))
        {
            return failHere("expected a value");
        }
        at += word.size();
        return true;
    }

    bool parseNumber(Json& out)
    {
        // Checked against JSON's rules first: from_chars takes more ("1.",
        // "inf").
        size_t end = at;
        auto digits = [&] {
            size_t from = end;
            while (end < text.size() && text[end] >= '0' && text[end] <= '9')
            {
                ++end;
            }
            return end - from;
        };
        auto next = [&](std::string_view any) {
            bool found = end < text.size() && any.find(text[end]) != std::string_view::npos;
            end += found ? 1 : 0;
            return found;
        };
        next("-");
        size_t whole = end;
        if (digits() == 0)
        {
            return failHere("expected a value");
        }
        if (text[whole] == '0' && end > whole + 1)
        {
            return failHere("a number can't start with 0");
        }
        if (next(".") && digits() == 0)
        {
            return failHere("expected digits after the point");
        }
        if (next("eE"))
        {
            next("+-");
            if (digits() == 0)
            {
                return failHere("expected digits in the exponent");
            }
        }
        double number = 0;
        if (std::from_chars(text.data() + at, text.data() + end, number).ec != std::errc{})
        {
            return failHere("this number is out of range");
        }
        at = end;
        out.value = number;
        return true;
    }

    std::optional<uint32_t> parseHex4()
    {
        uint32_t code = 0;
        const char* from = text.data() + at;
        if (at + 4 > text.size() || std::from_chars(from, from + 4, code, 16).ptr != from + 4)
        {
            return std::nullopt;
        }
        at += 4;
        return code;
    }

    bool parseString(std::string& out)
    {
        ++at; // the opening quote
        while (true)
        {
            // Everything up to the next character that means something.
            size_t from = at;
            while (at < text.size() && text[at] != '"' && text[at] != '\\' && static_cast<uint8_t>(text[at]) >= 0x20)
            {
                ++at;
            }
            out.append(text.substr(from, at - from));
            if (at >= text.size() || text[at] == '\n' || text[at] == '\r')
            {
                return failHere("this string never ends");
            }
            char c = text[at];
            if (c == '"')
            {
                ++at;
                return true;
            }
            if (c != '\\')
            {
                return failHere("control characters in a string must be written as escapes");
            }
            if (!parseEscape(out))
            {
                return false;
            }
        }
    }

    bool parseEscape(std::string& out)
    {
        ++at; // the backslash
        char c = peek();
        ++at;
        switch (c)
        {
        case '"': out += '"'; return true;
        case '\\': out += '\\'; return true;
        case '/': out += '/'; return true;
        case 'b': out += '\b'; return true;
        case 'f': out += '\f'; return true;
        case 'n': out += '\n'; return true;
        case 'r': out += '\r'; return true;
        case 't': out += '\t'; return true;
        case 'u': break;
        default: --at; return failHere("unknown escape in a string");
        }
        std::optional<uint32_t> code = parseHex4();
        if (!code)
        {
            return failHere("expected four hex digits after \\u");
        }
        char32_t character = *code;
        if (character >= 0xD800 && character < 0xDC00 && text.substr(at).starts_with("\\u"))
        {
            // Beyond U+FFFF, a character is written as a pair of escapes.
            size_t before = at;
            at += 2;
            std::optional<uint32_t> low = parseHex4();
            if (low && *low >= 0xDC00 && *low < 0xE000)
            {
                character = 0x10000 + ((character - 0xD800) << 10) + (*low - 0xDC00);
            }
            else
            {
                at = before; // not a pair: the next escape stands on its own
            }
        }
        if (character >= 0xD800 && character < 0xE000)
        {
            character = replacementCharacter; // half a pair
        }
        appendUtf8(out, character);
        return true;
    }

    // After an item: true to go on to the next, false at the end or on an
    // error (then `error` is set).
    bool another(char close)
    {
        if (!skipBlanks())
        {
            return false;
        }
        if (peek() == ',')
        {
            ++at;
            return skipBlanks() && !closes(close); // it may be a trailing comma
        }
        if (!closes(close))
        {
            failHere(close == ']' ? "expected ',' or ']'" : "expected ',' or '}'");
        }
        return false;
    }

    bool closes(char close)
    {
        if (peek() != close)
        {
            return false;
        }
        ++at;
        return true;
    }

    bool parseArray(Json& out, int depth)
    {
        ++at;
        Json::Array& items = out.value.emplace<Json::Array>();
        if (!skipBlanks() || closes(']'))
        {
            return error.empty();
        }
        do
        {
            if (!parseValue(items.emplace_back(), depth + 1))
            {
                return false;
            }
        } while (another(']'));
        return error.empty();
    }

    bool parseObject(Json& out, int depth)
    {
        ++at;
        Json::Object& members = out.value.emplace<Json::Object>();
        if (!skipBlanks() || closes('}'))
        {
            return error.empty();
        }
        do
        {
            if (peek() != '"')
            {
                return failHere("expected a name in quotes");
            }
            Json::Member& member = members.emplace_back();
            if (!parseString(member.first) || !skipBlanks())
            {
                return false;
            }
            if (!closes(':'))
            {
                return failHere("expected ':'");
            }
            if (!skipBlanks() || !parseValue(member.second, depth + 1))
            {
                return false;
            }
        } while (another('}'));
        return error.empty();
    }

    std::string_view text;
    size_t at = 0;
    size_t line = 1;
    size_t lineStart = 0;
    std::string error;
};

Result<Json> Json::parse(std::string_view text)
{
    return JsonParser(text).run();
}

} // namespace osmium
