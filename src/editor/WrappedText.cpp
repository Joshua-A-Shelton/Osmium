#include "editor/WrappedText.h"

#include <algorithm>

namespace osmium::editor {

namespace {

// Where the next character starts.
size_t nextCharacter(std::string_view text, size_t at)
{
    do
    {
        ++at;
    } while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80);
    return at;
}

// How much of the paragraph goes in its first line.
size_t lengthThatFits(std::string_view text, float width, const std::function<float(std::string_view)>& widthOf)
{
    size_t fits = 0;
    while (fits < text.size())
    {
        size_t word = text.find_first_not_of(' ', fits);
        size_t end = word == std::string_view::npos ? text.size() : std::min(text.find(' ', word), text.size());
        if (widthOf(text.substr(0, end)) > width)
        {
            break;
        }
        fits = end;
    }
    if (fits > 0)
    {
        return fits;
    }
    fits = nextCharacter(text, 0); // at least one, so it goes on
    for (size_t end = fits; end < text.size() && widthOf(text.substr(0, end)) <= width; end = nextCharacter(text, end))
    {
        fits = end;
    }
    return fits;
}

} // namespace

std::vector<std::string> wrapped(std::string_view text, float width, size_t mostLines,
                                 const std::function<float(std::string_view)>& widthOf)
{
    std::vector<std::string> lines;
    while (!text.empty())
    {
        size_t end = std::min(text.find('\n'), text.size());
        std::string_view paragraph = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        do
        {
            if (lines.size() == mostLines)
            {
                if (!lines.empty())
                {
                    lines.back() += "…";
                }
                return lines;
            }
            size_t length = paragraph.empty() ? 0 : lengthThatFits(paragraph, width, widthOf);
            lines.emplace_back(paragraph.substr(0, length));
            paragraph.remove_prefix(length);
            paragraph.remove_prefix(std::min(paragraph.find_first_not_of(' '), paragraph.size()));
        } while (!paragraph.empty());
    }
    return lines;
}

} // namespace osmium::editor
