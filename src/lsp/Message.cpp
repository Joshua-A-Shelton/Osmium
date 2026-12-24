#include "lsp/Message.h"

#include <algorithm>
#include <charconv>
#include <format>

namespace osmium::lsp {

namespace {

constexpr std::string_view blankLine = "\r\n\r\n";
constexpr size_t longestHeader = 4096;
constexpr size_t longestMessage = size_t{1} << 30;

// The length a header gives, or nothing.
std::optional<size_t> lengthIn(std::string_view header)
{
    constexpr std::string_view name = "content-length:";
    while (!header.empty())
    {
        std::string_view line = header.substr(0, header.find("\r\n"));
        header.remove_prefix(std::min(header.size(), line.size() + 2));
        bool isLength = line.size() > name.size() &&
                        std::ranges::equal(line.substr(0, name.size()), name, {},
                                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
        if (!isLength)
        {
            continue;
        }
        line.remove_prefix(name.size());
        line.remove_prefix(std::min(line.size(), line.find_first_not_of(' ')));
        size_t length = 0;
        auto [end, error] = std::from_chars(line.data(), line.data() + line.size(), length);
        return error == std::errc() && length <= longestMessage ? std::optional(length) : std::nullopt;
    }
    return std::nullopt;
}

} // namespace

std::string framed(std::string_view message)
{
    return std::format("Content-Length: {}{}{}", message.size(), blankLine, message);
}

std::optional<std::string> MessageReader::next()
{
    std::string_view rest = std::string_view(received).substr(position);
    size_t headerEnd = rest.find(blankLine);
    if (broken || headerEnd == std::string_view::npos)
    {
        broken = broken || rest.size() > longestHeader;
        return std::nullopt;
    }
    std::optional<size_t> length = lengthIn(rest.substr(0, headerEnd));
    if (!length)
    {
        broken = true;
        return std::nullopt;
    }
    size_t start = headerEnd + blankLine.size();
    if (rest.size() - start < *length)
    {
        return std::nullopt;
    }
    position += start + *length;
    return std::string(rest.substr(start, *length));
}

} // namespace osmium::lsp
