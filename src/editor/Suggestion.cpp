#include "editor/Suggestion.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

namespace osmium::editor {

namespace {

// The protocol's numbers for what an item is.
TextKind kindOf(int item)
{
    switch (item)
    {
    case 2:  // method
    case 3:  // function
    case 4:  // constructor
    case 24: // operator
        return TextKind::Function;
    case 7:  // class
    case 8:  // interface
    case 9:  // module: a namespace, say
    case 13: // enum
    case 22: // struct
    case 25: // type parameter
        return TextKind::Type;
    case 14: // keyword
        return TextKind::Keyword;
    case 17: // file
    case 19: // folder
        return TextKind::String;
    default:
        return TextKind::Plain;
    }
}

// Text without its places to fill in, and where those were.
struct Filled
{
    std::string text;
    std::vector<size_t> places;
};

// "f(${1:int a}, $2)$0": a place is $ and a number, or that in braces with
// what would be there. A backslash before a character takes its meaning away.
Filled withoutPlaces(std::string_view snippet)
{
    Filled filled;
    size_t depth = 0; // of braces that are left out
    for (size_t i = 0; i < snippet.size(); ++i)
    {
        char c = snippet[i];
        char next = i + 1 < snippet.size() ? snippet[i + 1] : '\0';
        auto isDigit = [](char d) { return d >= '0' && d <= '9'; };
        if (c == '\\' && next != '\0')
        {
            ++i;
            filled.text += depth == 0 ? std::string(1, next) : "";
        }
        else if (c == '$' && next == '{')
        {
            if (depth++ == 0)
            {
                filled.places.push_back(filled.text.size());
            }
            ++i;
        }
        else if (depth > 0)
        {
            depth -= c == '}' ? 1 : 0;
        }
        else if (c == '$' && isDigit(next))
        {
            filled.places.push_back(filled.text.size());
            while (i + 1 < snippet.size() && isDigit(snippet[i + 1]))
            {
                ++i;
            }
        }
        else
        {
            filled.text += c;
        }
    }
    // The commas between them aren't of any use alone.
    for (size_t i = filled.places.size(); i-- > 1;)
    {
        size_t from = filled.places[i - 1];
        size_t length = filled.places[i] - from;
        if (std::string_view(filled.text).substr(from, length).find_first_not_of(", ") == std::string_view::npos)
        {
            filled.text.erase(from, length);
            filled.places.erase(filled.places.begin() + static_cast<ptrdiff_t>(i));
            for (size_t j = i; j < filled.places.size(); ++j)
            {
                filled.places[j] -= length;
            }
        }
    }
    return filled;
}

std::string_view trimmed(std::string_view text)
{
    constexpr std::string_view blanks = " \t\r\n";
    size_t start = std::min(text.find_first_not_of(blanks), text.size());
    text.remove_prefix(start);
    return text.substr(0, text.find_last_not_of(blanks) + 1);
}

} // namespace

Suggestion suggestionOf(lsp::CompletionItem item, const buffer::Rope& text, lsp::PositionEncoding encoding)
{
    Suggestion result;
    result.kind = kindOf(item.kind);

    // clangd puts a dot before what needs an #include, and a space before the rest.
    std::string_view label = trimmed(item.label);
    constexpr std::string_view dot = "•";
    label.remove_prefix(label.starts_with(dot) ? dot.size() : 0);
    size_t filterAt = label.find(item.filter);
    size_t nameEnd = filterAt != std::string_view::npos ? filterAt + item.filter.size() : label.find('(');
    result.name = label.substr(0, nameEnd);
    result.parameters = label.substr(result.name.size());
    result.type = std::move(item.type);
    result.documentation = trimmed(item.documentation);
    result.filter = std::move(item.filter);

    Filled filled = item.isSnippet ? withoutPlaces(item.text) : Filled{std::move(item.text), {}};
    result.text = std::move(filled.text);
    if (filled.places.empty() && result.text.ends_with("<>"))
    {
        filled.places.push_back(result.text.size() - 1);
    }
    result.cursor = filled.places.empty() ? result.text.size() : filled.places.front();
    bool isCallable = result.kind == TextKind::Function || !filled.places.empty();
    size_t brackets = isCallable && !result.text.contains("operator") ? result.text.find_first_of("(<") : std::string::npos;
    result.brackets = std::min(brackets, result.text.size());

    for (lsp::TextEdit& other : item.others)
    {
        std::string_view line = trimmed(other.text);
        constexpr std::string_view include = "#include";
        if (line.starts_with(include) && !line.contains('\n'))
        {
            result.header = trimmed(line.substr(include.size()));
        }
        result.others.push_back({lsp::offsetOf(text, other.range.start, encoding),
                                 lsp::offsetOf(text, other.range.end, encoding), std::move(other.text)});
    }
    std::ranges::sort(result.others, {}, &Replacement::start);
    return result;
}

} // namespace osmium::editor
