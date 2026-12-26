#include "editor/ReferenceList.h"

#include "editor/Document.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <optional>
#include <tuple>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t tabWidth = 4; // which doesn't matter here

bool isInside(const ReferenceList::Reference& reference, const std::filesystem::path& folder)
{
    return folder.empty() || isWithin(reference.file, folder);
}

// Whether what's declared there has a body: a function or a class.
bool hasBody(const buffer::Rope& text, size_t nameEnd)
{
    constexpr size_t longest = 4000; // bytes, up to where the body begins
    size_t open = 0; // parentheses
    for (char c : text.text(nameEnd, std::min(text.size(), nameEnd + longest)))
    {
        open += c == '(' ? 1 : 0;
        open -= c == ')' && open > 0 ? 1 : 0;
        if (open == 0 && (c == '{' || c == ';'))
        {
            return c == '{';
        }
    }
    return false;
}

} // namespace

ReferenceList::ReferenceList(Host listHost, FileSession& openFiles) : host(std::move(listHost)), session(openFiles)
{
}

ReferenceList::Counts ReferenceList::count(const Content& content)
{
    size_t inside = static_cast<size_t>(std::ranges::count_if(
        content.references, [&](const Reference& reference) { return isInside(reference, content.folder); }));
    return {inside, content.references.size() - inside};
}

// --- What's shown -----------------------------------------------------------------

void ReferenceList::show(Content next, bool isSame, std::function<void()> shown)
{
    ++round;
    std::map<std::filesystem::path, buffer::Rope> open;
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        open[file->buffer.path()] = file->buffer.text();
        file->references.keepEdits();
    }
    host.runInBackground([this, round = round, next = std::move(next), isSame, open = std::move(open),
                          shown = std::move(shown)]() mutable -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        Counts counts = count(next);
        std::vector<Reference> all = std::exchange(next.references, {});
        std::erase_if(all, [&](const Reference& reference) { return !isInside(reference, next.folder); });
        std::ranges::sort(all, {}, &Reference::file);
        Read read;
        for (auto from = all.begin(); from != all.end();)
        {
            auto to = std::ranges::find_if(from, all.end(), [&](const Reference& r) { return r.file != from->file; });
            File file = {.path = from->file, .places = {}, .shown = {}, .savedRanges = {}};
            auto known = open.find(file.path);
            Result<Document> document = known == open.end() ? loadDocument(file.path, tabWidth) : Document{};
            buffer::Rope text = known != open.end() ? known->second : document ? document->text : buffer::Rope();
            for (const Reference& reference : std::ranges::subrange(from, to))
            {
                file.places.push_back({{lsp::offsetOf(text, reference.range.start, next.encoding),
                                        lsp::offsetOf(text, reference.range.end, next.encoding)},
                                       reference.kind});
                Place& place = file.places.back();
                if (place.kind == Reference::Kind::Overriding)
                {
                    place.kind = hasBody(text, place.range.end) ? Reference::Kind::Definition
                                                                : Reference::Kind::Declaration;
                }
            }
            from = to;
            // Without what isn't there, and what's there twice.
            std::erase_if(file.places, [](const Place& place) { return place.range.start >= place.range.end; });
            auto start = [](const Place& place) { return place.range.start; };
            std::ranges::stable_sort(file.places, {}, start);
            auto same = std::ranges::unique(file.places, {}, start);
            file.places.erase(same.begin(), same.end());
            if (!file.places.empty())
            {
                read.files.push_back(std::move(file));
                read.found.push_back(linesOf(read.files.back(), text));
            }
        }
        // In the tree's order.
        std::vector<std::pair<std::string, size_t>> order;
        for (size_t i = 0; i < read.files.size(); ++i)
        {
            order.emplace_back(project::listedPath(read.files[i].path, next.folder), i);
        }
        std::ranges::sort(order, project::isListedBefore, &std::pair<std::string, size_t>::first);
        Read sorted;
        for (const auto& [name, i] : order)
        {
            read.found[i].index = sorted.files.size();
            sorted.files.push_back(std::move(read.files[i]));
            sorted.found.push_back(std::move(read.found[i]));
        }
        return [this, round, next = std::move(next), isSame, counts, sorted = std::move(sorted),
                shown = std::move(shown)] {
            if (round != this->round)
            {
                return;
            }
            std::string name = isSame ? content.name : next.name; // it may have been renamed
            nameBefore = isSame ? nameBefore : "";
            content = next;
            content.name = std::move(name);
            outside = counts.outside;
            take(sorted, isSame);
            shown();
        };
    });
}

void ReferenceList::take(Read read, bool isSame)
{
    for (const std::unique_ptr<FileSession::File>& open : session.files())
    {
        auto file = std::ranges::find(read.files, open->buffer.path(), &File::path);
        for (size_t i = 0; file != read.files.end() && i < file->places.size(); ++i)
        {
            file->places[i].range = open->references.afterEdits(file->places[i].range);
        }
        open->references.forgetEdits();
    }
    std::optional<size_t> selectedStart; // the place it's at
    if (isSame && rowCount() > 0)
    {
        update();
        Row at = row(selected());
        selection = placeOf(selected());
        selectedStart = at.line ? std::optional(at.file->matchesOf(*at.line)[0].start) : std::nullopt;
    }
    letGo();
    std::vector<File> old = std::exchange(fileList, std::move(read.files));
    std::map<std::filesystem::path, size_t> oldAt = std::exchange(fileAt, {});
    foundInFiles = std::move(read.found);
    names = {};
    for (size_t i = 0; i < fileList.size(); ++i)
    {
        fileAt[fileList[i].path] = i;
        names.add(project::listedPath(fileList[i].path, content.folder));
    }
    if (!isSame)
    {
        forgetRows();
    }
    else
    {
        renumber([&](size_t index) {
            auto now = index < old.size() ? fileAt.find(old[index].path) : fileAt.end();
            return now != fileAt.end() ? now->second : fileList.size() + index;
        });
        for (size_t i = 0; i < fileList.size(); ++i)
        {
            auto before = oldAt.find(fileList[i].path);
            if (before == oldAt.end())
            {
                continue;
            }
            const File& known = old[before->second];
            fileList[i].isLeftOut = known.isLeftOut;
            for (const Place& place : known.places)
            {
                auto now = std::ranges::lower_bound(fileList[i].places, place.range.start, {},
                                                    [](const Place& each) { return each.range.start; });
                if (place.isLeftOut && now != fileList[i].places.end() && now->range.start == place.range.start)
                {
                    now->isLeftOut = true;
                }
            }
            leaveOutLines(i);
        }
    }
    std::erase_if(foundInFiles, [](const project::FileMatches& file) { return file.lines.empty(); });
    update();
    rowsChanged();
    if (selectedStart && selection.file < fileList.size())
    {
        auto file = std::ranges::lower_bound(foundInFiles, selection.file, {}, &project::FileMatches::index);
        if (file != foundInFiles.end() && file->index == selection.file)
        {
            for (size_t line = 0; line < file->lines.size(); ++line)
            {
                if (std::ranges::contains(file->matchesOf(line), *selectedStart, &TextRange::start))
                {
                    selection.line = file->lines[line].number;
                }
            }
        }
    }
    host.changed();
}

void ReferenceList::setWhole()
{
    if (std::exchange(content.isPartial, false))
    {
        host.changed();
    }
}

void ReferenceList::clear()
{
    ++round;
    letGo();
    fileList.clear();
    fileAt.clear();
    names = {};
    foundInFiles.clear();
    content = {};
    nameBefore.clear();
    outside = 0;
    forgetRows();
    rowsChanged();
}

void ReferenceList::letGo()
{
    for (File& file : fileList)
    {
        if (FileSession::File* open = session.find(file.number))
        {
            open->references.set({});
        }
    }
}

// The lines with places that are there and not left out.
project::FileMatches ReferenceList::linesOf(File& file, const buffer::Rope& text)
{
    project::FileMatches found;
    file.shown.clear();
    size_t lineEnd = 0;
    for (size_t i = 0; i < file.places.size() && !file.isLeftOut; ++i)
    {
        TextRange range = file.places[i].range;
        if (file.places[i].isLeftOut || range.start == range.end || range.end > text.size())
        {
            continue;
        }
        if (found.lines.empty() || range.start > lineEnd)
        {
            size_t line = text.lineOf(range.start);
            size_t start = text.lineStart(line);
            lineEnd = text.lineEnd(line);
            project::addLine(found, text.text(start, lineEnd), start, static_cast<uint32_t>(line), range.start);
        }
        found.matches.push_back(range);
        file.shown.push_back(i);
    }
    return found;
}

// Takes away the lines with a place that is left out.
void ReferenceList::leaveOutLines(size_t index)
{
    File& file = fileList[index];
    project::FileMatches matches = foundInFiles[index]; // at first, every file has some
    for (size_t line = matches.lines.size(); line-- > 0;)
    {
        auto first = file.shown.begin() + matches.lines[line].firstMatch;
        auto last = first + static_cast<std::ptrdiff_t>(matches.matchesOf(line).size());
        if (std::any_of(first, last, [&](size_t place) { return file.places[place].isLeftOut; }))
        {
            std::for_each(first, last, [&](size_t place) { file.places[place].isLeftOut = true; });
            file.shown.erase(first, last);
            matches = withoutLine(matches, line);
        }
    }
    matches = file.isLeftOut ? project::FileMatches() : std::move(matches);
    matches.index = index;
    foundInFiles[index] = std::move(matches);
}

void ReferenceList::replaceFound(size_t file, project::FileMatches matches)
{
    matches.index = file;
    auto at = std::ranges::lower_bound(foundInFiles, file, {}, &project::FileMatches::index);
    if (at != foundInFiles.end() && at->index == file)
    {
        at = foundInFiles.erase(at);
    }
    if (!matches.lines.empty())
    {
        foundInFiles.insert(at, std::move(matches));
    }
}

void ReferenceList::leaveOut(const Row& row)
{
    size_t index = row.file->index;
    File& file = fileList[index];
    if (!row.line)
    {
        file.isLeftOut = true;
        replaceFound(index, {});
        rowsChanged();
        return;
    }
    const project::FileMatches& matches = *row.file;
    size_t first = matches.lines[*row.line].firstMatch;
    size_t count = matches.matchesOf(*row.line).size();
    for (size_t i = first; i < first + count; ++i)
    {
        file.places[file.shown[i]].isLeftOut = true;
    }
    file.shown.erase(file.shown.begin() + static_cast<std::ptrdiff_t>(first),
                     file.shown.begin() + static_cast<std::ptrdiff_t>(first + count));
    replaceFound(index, withoutLine(matches, *row.line));
    rowsChanged();
}

// --- Files that change ------------------------------------------------------------

bool ReferenceList::update()
{
    if (fileList.empty())
    {
        return false;
    }
    bool isDifferent = false;
    for (const std::unique_ptr<FileSession::File>& open : session.files())
    {
        auto at = fileAt.find(open->buffer.path());
        if (at != fileAt.end())
        {
            File& file = fileList[at->second];
            if (file.number != open->number || file.version != open->references.version())
            {
                follow(at->second, *open);
                isDifferent = true;
            }
            if (!open->buffer.hasEdits())
            {
                file.savedRanges = open->references.all();
            }
        }
    }
    for (size_t i = 0; i < fileList.size(); ++i)
    {
        File& file = fileList[i];
        FileSession::File* open = file.number != 0 ? session.find(file.number) : nullptr;
        if (file.number != 0 && (!open || open->buffer.path() != file.path))
        {
            // Without edits that weren't saved.
            file.number = 0;
            for (size_t place = 0; place < file.savedRanges.size(); ++place)
            {
                file.places[place].range = file.savedRanges[place];
            }
            readAgain(i);
        }
    }
    if (isDifferent)
    {
        rowsChanged();
    }
    return isDifferent;
}

// Has the file's lines as they are in the editor.
void ReferenceList::follow(size_t index, FileSession::File& open)
{
    File& file = fileList[index];
    if (file.number != open.number) // it has just been opened
    {
        std::vector<TextRange> ranges;
        for (const Place& place : file.places)
        {
            ranges.push_back(place.range);
        }
        file.number = open.number;
        file.savedRanges = ranges;
        open.references.set(std::move(ranges));
    }
    // The selection stays at its place, whose line may be another one now.
    std::optional<size_t> selectedPlace;
    auto found = std::ranges::lower_bound(foundInFiles, index, {}, &project::FileMatches::index);
    if (selection.file == index && selection.line && found != foundInFiles.end() && found->index == index)
    {
        auto line = std::ranges::find(found->lines, *selection.line, &project::FoundLine::number);
        selectedPlace = line != found->lines.end() ? std::optional(file.shown[line->firstMatch]) : std::nullopt;
    }
    file.version = open.references.version();
    for (size_t i = 0; i < file.places.size(); ++i)
    {
        file.places[i].range = open.references.all()[i];
    }
    const buffer::Rope& text = open.buffer.text();
    replaceFound(index, linesOf(file, text));
    if (selectedPlace)
    {
        size_t start = std::min(file.places[*selectedPlace].range.start, text.size());
        selection.line = static_cast<uint32_t>(text.lineOf(start));
    }
}

// Has the file's lines as they are on disk.
void ReferenceList::readAgain(size_t index)
{
    host.runInBackground([this, round = round, index, file = fileList[index]]() mutable -> std::function<void()> {
        Result<Document> document = loadDocument(file.path, tabWidth);
        project::FileMatches matches;
        if (document)
        {
            matches = linesOf(file, document->text);
        }
        return [this, round, index, file = std::move(file), matches = std::move(matches)] {
            // Unless it has been opened, or something was left out meanwhile.
            if (round != this->round || fileList[index].number != 0)
            {
                return;
            }
            auto key = [](const Place& place) {
                return std::tuple(place.range.start, place.range.end, place.isLeftOut);
            };
            if (fileList[index].isLeftOut != file.isLeftOut ||
                !std::ranges::equal(fileList[index].places, file.places, {}, key, key))
            {
                readAgain(index);
                return;
            }
            fileList[index].shown = file.shown;
            replaceFound(index, matches);
            rowsChanged();
        };
    });
}

void ReferenceList::changedOnDisk(const std::filesystem::path& path, const std::vector<ReplacedText>& edits)
{
    auto at = fileAt.find(path);
    if (at == fileAt.end() || fileList[at->second].number != 0)
    {
        return;
    }
    for (Place& place : fileList[at->second].places)
    {
        for (const ReplacedText& each : edits)
        {
            place.range = rangeAfter(place.range, each.offset, each.removed, each.inserted);
        }
    }
    readAgain(at->second);
}

void ReferenceList::rename(const std::string& from, const std::string& to, const std::vector<Places>& changed)
{
    update();
    nameBefore.clear();
    bool isOfIt = std::ranges::any_of(changed, [&](const Places& in) {
        auto at = fileAt.find(in.file);
        return at != fileAt.end() && std::ranges::any_of(fileList[at->second].places, [&](const Place& place) {
            return std::ranges::binary_search(in.places, place.range.start, {}, &TextRange::start);
        });
    });
    if (content.kind == Kind::References && content.name == from && isOfIt)
    {
        nameBefore = std::exchange(content.name, to);
        host.changed();
    }
}

void ReferenceList::undoRename()
{
    if (!nameBefore.empty())
    {
        content.name = std::exchange(nameBefore, {});
        host.changed();
    }
}

// --- What to show of it -----------------------------------------------------------

std::string ReferenceList::summary() const
{
    size_t count = 0;
    for (const project::FileMatches& file : foundInFiles)
    {
        count += file.matches.size();
    }
    if (count == 0)
    {
        return "No references";
    }
    if (content.kind == Kind::MacroDefinitions)
    {
        return std::format("{}: {} {} in macro definitions", content.name, count, count == 1 ? "place" : "places");
    }
    std::string text = std::format("{}: {}{} {} in {} {}", content.name, count, content.isCut ? "+" : "",
                                   count == 1 && !content.isCut ? "reference" : "references", foundInFiles.size(),
                                   foundInFiles.size() == 1 ? "file" : "files");
    text += outside > 0 ? std::format(" ({} outside the folder)", outside) : "";
    return content.isPartial ? text + ". Still indexing…" : text;
}

std::string_view ReferenceList::wordFor(const Row& row) const
{
    if (!row.line || content.kind != Kind::References)
    {
        return {};
    }
    const File& file = fileList[row.file->index];
    size_t first = row.file->lines[*row.line].firstMatch;
    std::string_view word;
    for (size_t i = first; i < first + row.file->matchesOf(*row.line).size(); ++i)
    {
        switch (file.places[file.shown[i]].kind)
        {
        case Reference::Kind::Definition:
            return "definition";
        case Reference::Kind::Declaration:
            word = "declaration";
            break;
        case Reference::Kind::Use:
        case Reference::Kind::Overriding: // which it isn't any more
            break;
        }
    }
    return word;
}

ReferenceList::Target ReferenceList::target(const Row& row) const
{
    const project::FoundLine& line = row.file->lines[*row.line];
    TextRange range = row.file->matchesOf(*row.line)[0];
    std::string_view text = row.file->textOf(*row.line);
    return {fileList[row.file->index].path, range,
            std::string(text.substr(std::min<size_t>(range.start - line.offset, text.size()), range.end - range.start)),
            line.number};
}

} // namespace osmium::editor
