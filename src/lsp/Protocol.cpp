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

std::vector<Location> readLocations(const Json& result)
{
    std::vector<Location> locations;
    auto add = [&](const Json& item) {
        // A Location or a LocationLink.
        const Json* uri = item.find("uri") ? item.find("uri") : item.find("targetUri");
        const Json* range = item.find("range") ? item.find("range") : item.find("targetSelectionRange");
        std::filesystem::path file = pathOf(readText(uri));
        std::optional<Range> where = readRange(range);
        if (Location location = {file, where.value_or(Range())};
            !file.empty() && where && !std::ranges::contains(locations, location))
        {
            locations.push_back(std::move(location));
        }
    };
    if (result.array())
    {
        std::ranges::for_each(*result.array(), add);
    }
    else if (result.object())
    {
        add(result);
    }
    return locations;
}

std::optional<Hover> readHover(const Json& result)
{
    const Json* contents = result.object() ? result.find("contents") : nullptr;
    if (!contents)
    {
        return std::nullopt;
    }
    Hover hover;
    hover.range = readRange(result.find("range"));
    // One text, or in the protocol's older form several; code may be given
    // with its language.
    auto add = [&](const Json& part) {
        const Json* language = part.object() ? part.find("language") : nullptr;
        std::string text = part.object() ? readText(part.find("value")) : readText(&part);
        if (language)
        {
            text = std::format("```{}\n{}\n```", readText(language), text);
        }
        hover.text += hover.text.empty() || text.empty() ? "" : "\n\n";
        hover.text += text;
    };
    contents->array() ? void(std::ranges::for_each(*contents->array(), add)) : add(*contents);
    return hover.text.empty() ? std::nullopt : std::optional(std::move(hover));
}

namespace {

std::optional<TextEdit> readEdit(const Json* value)
{
    if (!value || !value->object())
    {
        return std::nullopt;
    }
    // An InsertReplaceEdit has two ranges; the smaller one is as for the others.
    const Json* range = value->find("range") ? value->find("range") : value->find("insert");
    std::optional<Range> where = readRange(range);
    return where ? std::optional(TextEdit{*where, readText(value->find("newText"))}) : std::nullopt;
}

} // namespace

std::vector<FileEdits> readWorkspaceEdit(const Json& result)
{
    std::vector<FileEdits> files;
    auto add = [&](std::string_view uri, const Json* edits) {
        std::filesystem::path path = pathOf(uri);
        if (path.empty() || !edits || !edits->array())
        {
            return;
        }
        auto file = std::ranges::find(files, path, &FileEdits::file);
        if (file == files.end())
        {
            files.push_back({std::move(path), {}});
            file = files.end() - 1;
        }
        for (const Json& each : *edits->array())
        {
            if (std::optional<TextEdit> edit = readEdit(&each))
            {
                file->edits.push_back(std::move(*edit));
            }
        }
    };
    // In one of two forms. The newer one comes first, if there are both.
    if (const Json* changes = result.object() ? result.find("documentChanges") : nullptr; changes && changes->array())
    {
        for (const Json& change : *changes->array())
        {
            const Json* document = change.find("textDocument");
            add(readText(document ? document->find("uri") : nullptr), change.find("edits"));
        }
    }
    else if (changes = result.object() ? result.find("changes") : nullptr; changes && changes->object())
    {
        for (const auto& [uri, edits] : *changes->object())
        {
            add(uri, &edits);
        }
    }
    for (FileEdits& file : files)
    {
        std::ranges::sort(file.edits, {}, [](const TextEdit& edit) { return edit.range.start; });
    }
    return files;
}

Completions readCompletions(const Json& result)
{
    Completions completions;
    const Json* list = result.object() ? result.find("items") : &result;
    if (const Json* isIncomplete = result.object() ? result.find("isIncomplete") : nullptr)
    {
        completions.isWhole = !(isIncomplete->boolean() && *isIncomplete->boolean());
    }
    if (!list || !list->array())
    {
        return completions;
    }
    struct Sorted
    {
        std::string by;
        CompletionItem item;
    };
    std::vector<Sorted> items;
    constexpr size_t snippet = 2; // the protocol's number for it
    for (const Json& from : *list->array())
    {
        CompletionItem item;
        item.label = readText(from.find("label"));
        if (item.label.empty())
        {
            continue;
        }
        auto otherwise = [&](std::string_view name) {
            std::string text = readText(from.find(name));
            return text.empty() ? item.label : text;
        };
        item.filter = otherwise("filterText");
        item.type = readText(from.find("detail"));
        const Json* documentation = from.find("documentation");
        item.documentation = readText(documentation && documentation->object() ? documentation->find("value") : documentation);
        item.kind = static_cast<int>(std::min<size_t>(readCount(from.find("kind")), 1000));
        item.text = otherwise("insertText");
        item.isSnippet = readCount(from.find("insertTextFormat")) == snippet;
        if (std::optional<TextEdit> edit = readEdit(from.find("textEdit")))
        {
            item.text = std::move(edit->text);
            item.range = edit->range;
        }
        if (const Json* others = from.find("additionalTextEdits"); others && others->array())
        {
            for (const Json& other : *others->array())
            {
                if (std::optional<TextEdit> edit = readEdit(&other))
                {
                    item.others.push_back(std::move(*edit));
                }
            }
        }
        items.push_back({otherwise("sortText"), std::move(item)});
    }
    std::ranges::stable_sort(items, {}, &Sorted::by);
    for (Sorted& sorted : items)
    {
        completions.items.push_back(std::move(sorted.item));
    }
    return completions;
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
    // Each is a boolean, or an object with more about it.
    auto has = [&](std::string_view name) {
        const Json* provider = given->find(name);
        return provider && (provider->object() || (provider->boolean() && *provider->boolean()));
    };
    capabilities.findsDefinitions = has("definitionProvider");
    capabilities.findsDeclarations = has("declarationProvider");
    capabilities.findsReferences = has("referencesProvider");
    capabilities.findsImplementations = has("implementationProvider");
    capabilities.renames = has("renameProvider");
    capabilities.hovers = has("hoverProvider");
    capabilities.completes = has("completionProvider");
    const Json* starters = capabilities.completes ? given->find("completionProvider")->find("triggerCharacters") : nullptr;
    if (starters && starters->array())
    {
        for (const Json& starter : *starters->array())
        {
            capabilities.completionStarters += readText(&starter);
        }
    }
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
        {"definition", object({{"linkSupport", Json(true)}})},
        {"declaration", object({{"linkSupport", Json(true)}})},
        {"implementation", object({{"linkSupport", Json(true)}})},
        {"references", object({})},
        {"rename", object({})},
        {"hover", object({{"contentFormat", Json(Array{Json("markdown"), Json("plaintext")})}})},
        {"completion",
         object({{"completionItem", object({{"snippetSupport", Json(true)},
                                            {"documentationFormat", Json(Array{Json("plaintext")})}})}})},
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
             {"window", object({{"workDoneProgress", Json(true)}})},
         })},
    });
}

Json toJson(Position position)
{
    return object({{"line", Json(static_cast<double>(position.line))},
                   {"character", Json(static_cast<double>(position.character))}});
}

Json toJson(const Range& range)
{
    return object({{"start", toJson(range.start)}, {"end", toJson(range.end)}});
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
