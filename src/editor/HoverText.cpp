#include "editor/HoverText.h"

#include "core/Characters.h"

#include <algorithm>
#include <cstddef>
#include <optional>

namespace osmium::editor {

namespace {

std::string_view trimmed(std::string_view text)
{
    constexpr std::string_view blanks = " \t\r";
    text.remove_prefix(std::min(text.find_first_not_of(blanks), text.size()));
    return text.substr(0, text.find_last_not_of(blanks) + 1);
}

// Without the marks for code, or the backslashes that keep a character from
// being a mark.
std::string plain(std::string_view line)
{
    std::string text;
    for (size_t i = 0; i < line.size(); ++i)
    {
        constexpr std::string_view marks = "\\`*_{}[]<>()#+-.!|~&";
        bool isEscape = line[i] == '\\' && i + 1 < line.size() && marks.contains(line[i + 1]);
        i += isEscape ? 1 : 0;
        if (isEscape || line[i] != '`')
        {
            text += line[i];
        }
    }
    return text;
}

bool hasWord(std::string_view text, std::string_view word)
{
    auto isPart = [&](size_t at) { return at < text.size() && isWordCharacter(static_cast<unsigned char>(text[at])); };
    for (size_t at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1))
    {
        if (!(at > 0 && isPart(at - 1)) && !isPart(at + word.size()))
        {
            return true;
        }
    }
    return false;
}

// What clangd says before the comment, a paragraph for each:
//
//   ### variable `most`
//   ---
//   Type: `const int`
//
//   Value = `32 (0x20)`
class Facts
{
public:
    // Whether the line is one of them, and not the comment's.
    bool take(std::string_view line)
    {
        if (isOver)
        {
            return false;
        }
        if (inParameters)
        {
            inParameters = line.starts_with("- ") || !anyParameter;
            anyParameter = anyParameter || line.starts_with("- ");
            if (inParameters || line.empty())
            {
                return true;
            }
        }
        if (line.starts_with("Type: "))
        {
            type = plain(line);
        }
        else if (line.starts_with("Value = "))
        {
            value = plain(line);
        }
        else if (line.starts_with("Parameters:"))
        {
            inParameters = true;
            anyParameter = false;
        }
        else
        {
            constexpr std::string_view others[] = {"### ",     "→ ",       "provided by ",       "Size: ",
                                                   "Offset: ", "Passed ", "Template Parameters:"};
            isOver = !line.empty() && line != "---" &&
                     std::ranges::none_of(others, [&](std::string_view start) { return line.starts_with(start); });
        }
        return !isOver;
    }

    std::string type;
    std::string value;

private:
    bool inParameters = false;
    bool anyParameter = false;
    bool isOver = false;
};

} // namespace

HoverText readHoverText(std::string_view markdown)
{
    HoverText result;
    // Only clangd's begins like this.
    std::optional<Facts> facts = markdown.starts_with("### ") ? std::optional<Facts>(std::in_place) : std::nullopt;
    bool isCode = false;
    bool isFirstCode = true; // the declaration; others belong to the comment
    size_t blankLines = 0;
    while (!markdown.empty())
    {
        size_t end = std::min(markdown.find('\n'), markdown.size());
        std::string_view line = markdown.substr(0, end);
        markdown.remove_prefix(std::min(end + 1, markdown.size()));
        line.remove_suffix(line.ends_with('\r') ? 1 : 0);
        if (trimmed(line).starts_with("```"))
        {
            isFirstCode = isFirstCode && !(isCode && !result.declaration.empty());
            isCode = !isCode;
            continue;
        }
        if (isCode && isFirstCode)
        {
            result.declaration += result.declaration.empty() ? "" : "\n";
            result.declaration += line;
            continue;
        }
        std::string_view content = isCode ? line : trimmed(line);
        if (!isCode && facts && facts->take(content))
        {
            continue;
        }
        if (content.empty() || (!isCode && content == "---"))
        {
            ++blankLines;
            continue;
        }
        if (!result.comment.empty())
        {
            result.comment += blankLines > 0 ? "\n\n" : "\n";
        }
        blankLines = 0;
        result.comment += isCode ? std::string(content) : plain(content);
    }
    if (facts)
    {
        bool isDeduced = hasWord(result.declaration, "auto");
        result.more = isDeduced ? facts->type : "";
        result.more += !result.more.empty() && !facts->value.empty() ? "   " : "";
        result.more += facts->value;
    }
    return result;
}

} // namespace osmium::editor
