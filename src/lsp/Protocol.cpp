#include "lsp/Protocol.h"

#include "core/File.h"
#include "core/Utf8.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace osmium::lsp {

namespace {

size_t utf16Length(char32_t character)
{
    return character >= 0x10000 ? 2 : 1;
}

size_t readCount(const Json* value)
{
    const double* number = value ? value->number() : nullptr;
    return number && *number > 0 ? static_cast<size_t>(std::min(*number, 4e9)) : 0;
}

std::optional<Position> readPosition(const Json* value)
{
    if (!value || !value->object())
    {
        return std::nullopt;
    }
    return Position{readCount(value->find("line")), readCount(value->find("character"))};
}

std::optional<Range> readRange(const Json* value)
{
    if (!value)
    {
        return std::nullopt;
    }
    std::optional<Position> start = readPosition(value->find("start"));
    std::optional<Position> end = readPosition(value->find("end"));
    return start && end ? std::optional(Range{*start, std::max(*start, *end)}) : std::nullopt;
}

std::string readText(const Json* value)
{
    if (value && value->number())
    {
        return std::format("{}", *value->number());
    }
    return value && value->string() ? *value->string() : "";
}

int hexDigit(char c)
{
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
}

Json object(Json::Object members)
{
    return Json(std::move(members));
}

} // namespace

// --- Places -----------------------------------------------------------------------

Position positionOf(const buffer::Rope& text, size_t offset, PositionEncoding encoding)
{
    size_t line = text.lineOf(offset);
    size_t start = text.lineStart(line);
    if (encoding == PositionEncoding::Utf8)
    {
        return {line, offset - start};
    }
    std::string before = text.text(start, offset);
    size_t count = 0;
    for (size_t i = 0; i < before.size();)
    {
        count += utf16Length(decodeUtf8(before, i));
    }
    return {line, count};
}

size_t offsetOf(const buffer::Rope& text, Position position, PositionEncoding encoding)
{
    if (position.line >= text.lineCount())
    {
        return text.size();
    }
    size_t start = text.lineStart(position.line);
    size_t end = text.lineEnd(position.line);
    if (end > start && text.text(end - 1, end) == "\r")
    {
        --end;
    }
    // A character is at most 4 bytes, and at least one unit in any encoding.
    size_t longest = std::min(end - start, position.character > SIZE_MAX / 4 ? SIZE_MAX : position.character * 4);
    std::string content = text.text(start, start + longest);
    size_t offset = 0;
    size_t count = 0;
    while (offset < content.size() && count < position.character)
    {
        size_t next = offset;
        char32_t character = decodeUtf8(content, next);
        count += encoding == PositionEncoding::Utf8 ? next - offset : utf16Length(character);
        if (count > position.character)
        {
            break; // it's inside this one
        }
        offset = next;
    }
    return start + offset;
}

std::string uriOf(const std::filesystem::path& path)
{
    std::string text = pathText(path);
    std::ranges::replace(text, '\\', '/');
#if !defined(_WIN32)
    text = pathText(path); // a backslash is part of a name
#endif
    std::string uri = text.starts_with('/') ? "file://" : "file:///";
    for (char c : text)
    {
        bool isPlain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                       std::string_view("/-._~").contains(c);
#if defined(_WIN32)
        isPlain = isPlain || c == ':'; // after the drive
#endif
        isPlain ? void(uri += c) : void(uri += std::format("%{:02X}", static_cast<unsigned char>(c)));
    }
    return uri;
}

std::filesystem::path pathOf(std::string_view uri)
{
    constexpr std::string_view scheme = "file://";
    if (!uri.starts_with(scheme))
    {
        return {};
    }
    uri.remove_prefix(scheme.size());
    std::string text;
    for (size_t i = 0; i < uri.size(); ++i)
    {
        int high = uri[i] == '%' && i + 2 < uri.size() ? hexDigit(uri[i + 1]) : -1;
        int low = high >= 0 ? hexDigit(uri[i + 2]) : -1;
        if (low >= 0)
        {
            text += static_cast<char>(high * 16 + low);
            i += 2;
        }
        else
        {
            text += uri[i];
        }
    }
#if defined(_WIN32)
    if (text.size() >= 3 && text[0] == '/' && text[2] == ':') // "/c:/..."
    {
        text.erase(0, 1);
        text[0] = text[0] >= 'a' && text[0] <= 'z' ? static_cast<char>(text[0] - 32) : text[0];
    }
    else if (!text.starts_with('/'))
    {
        text = "//" + text; // on another computer
    }
    std::ranges::replace(text, '/', '\\');
#endif
    return pathFromText(text);
}

// --- Messages ---------------------------------------------------------------------

std::optional<PublishedDiagnostics> readDiagnostics(const Json& parameters)
{
    PublishedDiagnostics published;
    published.file = pathOf(readText(parameters.find("uri")));
    const Json* list = parameters.find("diagnostics");
    if (published.file.empty() || !list || !list->array())
    {
        return std::nullopt;
    }
    if (const Json* version = parameters.find("version"); version && version->number())
    {
        published.version = static_cast<int64_t>(*version->number());
    }
    for (const Json& item : *list->array())
    {
        std::optional<Range> range = readRange(item.find("range"));
        if (!range)
        {
            continue;
        }
        size_t severity = readCount(item.find("severity"));
        published.diagnostics.push_back({
            .range = *range,
            .severity = severity >= 1 && severity <= 4 ? static_cast<Severity>(severity) : Severity::Error,
            .message = readText(item.find("message")),
            .source = readText(item.find("source")),
            .code = readText(item.find("code")),
        });
    }
    return published;
}

ServerCapabilities readCapabilities(const Json& initializeResult)
{
    ServerCapabilities capabilities;
    const Json* given = initializeResult.find("capabilities");
    if (!given)
    {
        return capabilities;
    }
    if (readText(given->find("positionEncoding")) == "utf-8")
    {
        capabilities.encoding = PositionEncoding::Utf8;
    }
    const Json* sync = given->find("textDocumentSync");
    const Json* change = sync && sync->object() ? sync->find("change") : sync;
    capabilities.takesChanges = readCount(change) == 2;
    return capabilities;
}

Json initializeParameters(const std::filesystem::path& root)
{
    using Array = Json::Array;
    Json folders;
    if (!root.empty())
    {
        folders = Json(Array{object({{"uri", Json(uriOf(root))}, {"name", Json(pathText(root.filename()))}})});
    }
    Json textDocument = object({
        {"synchronization", object({{"didSave", Json(true)}})},
        {"publishDiagnostics", object({{"versionSupport", Json(true)}})},
    });
    return object({
        {"processId", Json()},
        {"clientInfo", object({{"name", Json("Osmium")}})},
        {"rootUri", root.empty() ? Json() : Json(uriOf(root))},
        {"workspaceFolders", folders},
        {"capabilities",
         object({
             {"general", object({{"positionEncodings", Json(Array{Json("utf-8"), Json("utf-16")})}})},
             {"textDocument", textDocument},
             {"workspace", object({{"workspaceFolders", Json(true)}})},
         })},
    });
}

Json toJson(const Range& range)
{
    auto position = [](Position p) {
        return object({{"line", Json(static_cast<double>(p.line))},
                       {"character", Json(static_cast<double>(p.character))}});
    };
    return object({{"start", position(range.start)}, {"end", position(range.end)}});
}

std::string validText(std::string text)
{
    for (size_t offset = 0; offset < text.size();)
    {
        size_t start = offset;
        if (decodeUtf8(text, offset) == replacementCharacter && text.compare(start, 3, "\xEF\xBF\xBD") != 0)
        {
            std::fill(text.begin() + static_cast<ptrdiff_t>(start), text.begin() + static_cast<ptrdiff_t>(offset), '?');
        }
    }
    return text;
}

} // namespace osmium::lsp
