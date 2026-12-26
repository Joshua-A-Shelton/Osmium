#include "editor/Rename.h"

#include "core/File.h"
#include "editor/Document.h"
#include "project/FileReplace.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

namespace osmium::editor {

namespace {

// Asking for this new name tells where the old one is.
constexpr std::string_view madeUpName = "osmium_asks_where_it_is";

const std::string cannotBeRenamed = "This can't be renamed";
const std::string stillIndexing = "clangd is still indexing the project. Try again when it's done";
const std::string stillRenaming = "Still renaming. Try again when it's done";
const std::string aboutMacros = "renaming: macros"; // a notice

std::vector<TextRange> rangesOf(const std::vector<lsp::TextEdit>& edits, const buffer::Rope& text,
                                lsp::PositionEncoding encoding)
{
    std::vector<TextRange> ranges;
    for (const lsp::TextEdit& edit : edits)
    {
        ranges.push_back(
            {lsp::offsetOf(text, edit.range.start, encoding), lsp::offsetOf(text, edit.range.end, encoding)});
    }
    std::ranges::sort(ranges, {}, &TextRange::start);
    auto same = std::ranges::unique(ranges);
    ranges.erase(same.begin(), same.end());
    return ranges;
}

// Both in order. What's in both of them, or overlaps, is there once.
std::vector<TextRange> together(const std::vector<TextRange>& a, const std::vector<TextRange>& b)
{
    std::vector<TextRange> all;
    std::ranges::merge(a, b, std::back_inserter(all), {}, &TextRange::start, &TextRange::start);
    auto same = std::ranges::unique(all, [](const TextRange& x, const TextRange& y) { return y.start < x.end; });
    all.erase(same.begin(), same.end());
    return all;
}

FileChanges::Change changeOf(const std::string& oldName, const std::string& newName)
{
    return [oldName, newName](std::string_view text, std::span<const TextRange> places) {
        return project::replaceName(text, oldName, newName, places);
    };
}

} // namespace

Rename::Rename(Host renameHost, NameSearch::Host searchHost, FileSession& openFiles, LanguageServers& languageServers,
               const Languages& allLanguages)
    : host(std::move(renameHost)), runInBackground(searchHost.runInBackground), session(openFiles),
      servers(languageServers), languages(allLanguages),
      changes(
          {
              .progress =
                  [this](bool isUndo, size_t files, size_t ofFiles) {
                      session.showMessage(
                          std::format("{}… {} of {} files", isUndo ? "Undoing" : "Renaming", files, ofFiles));
                  },
              .done = [this](const FileChanges::Outcome& outcome) { finished(outcome); },
              .changedOnDisk = host.changedOnDisk,
          },
          session),
      search(std::move(searchHost))
{
}

// --- Where the name is ------------------------------------------------------------

void Rename::start(uint64_t number, View view)
{
    cancel();
    servers.cancel(std::exchange(question, 0));
    uint64_t asked = ++round;
    if (isRunning())
    {
        session.showMessage(stillRenaming, true);
        return;
    }
    FileSession::File* file = session.find(number);
    if (file->buffer.isReadOnly())
    {
        session.showMessage("This file is read-only", true);
        return;
    }
    size_t cursor = view()->primaryCursor().head;
    // The answers only count if the user hasn't gone on.
    auto stillThere = [this, asked, number, view, cursor, version = file->buffer.version()]() -> FileSession::File* {
        FileSession::File* now = asked == round ? session.find(number) : nullptr;
        bool isSame = now && view() && view()->primaryCursor().head == cursor && now->buffer.version() == version;
        return isSame ? now : nullptr;
    };
    auto located = [this, stillThere, view, cursor](const Result<LanguageServers::Renaming>& found) {
        question = 0;
        FileSession::File* now = stillThere();
        if (!now)
        {
            return;
        }
        auto edits = found ? std::ranges::find(found->files, now->buffer.path(), &lsp::FileEdits::file)
                           : std::vector<lsp::FileEdits>::const_iterator();
        std::vector<TextRange> places;
        if (found && edits != found->files.end())
        {
            places = rangesOf(edits->edits, now->buffer.text(), found->encoding);
        }
        auto typed = std::ranges::find_if(
            places, [&](const TextRange& place) { return place.start <= cursor && cursor <= place.end; });
        if (typed == places.end() || typed->start == typed->end)
        {
            session.showMessage(cannotBeRenamed);
            return;
        }
        std::string name = now->buffer.text().text(typed->start, typed->end);
        TextRange typedPlace = *typed;
        std::erase_if(places, [&](const TextRange& place) {
            return now->buffer.text().text(place.start, place.end) != name;
        });
        size_t index = static_cast<size_t>(std::ranges::find(places, typedPlace) - places.begin());
        auto beginIf = [this, stillThere, view, places, index](bool isLocal) {
            question = 0;
            FileSession::File* same = stillThere();
            if (!same)
            {
                return;
            }
            if (!isLocal && servers.isIndexing(same->buffer))
            {
                session.showMessage(stillIndexing);
                return;
            }
            begin(same->number, view, places, index, isLocal);
        };
        question = servers.findIfLocal(now->buffer, typedPlace.start, beginIf);
        if (question == 0)
        {
            beginIf(false);
        }
    };
    question = servers.rename(file->buffer, cursor, std::string(madeUpName), located);
    if (question == 0)
    {
        session.showMessage(cannotBeRenamed);
    }
}

// --- Typing it --------------------------------------------------------------------

void Rename::begin(uint64_t number, View view, std::vector<TextRange> places, size_t typed, bool isLocal)
{
    FileSession::File* file = session.find(number);
    TextState& state = *view();
    state.keepPrimaryCursor();
    std::string name = file->buffer.text().text(places[typed].start, places[typed].end);
    typing.emplace(Typing{
        .view = std::move(view),
        .file = number,
        .oldName = name,
        .text = file->buffer.text(),
        .version = file->buffer.version(),
        .cursor = state.primaryCursor().head,
        .places = std::move(places),
        .typed = typed,
        .mentions = std::nullopt,
        .isLocal = isLocal,
        .inComments = false,
        .nameBuffer = std::make_unique<Buffer>(
            Document{.path = {}, .text = buffer::Rope(name), .stamp = {}, .realPath = {}}),
        .name = nullptr,
        .shownName = name,
        .shown = {},
    });
    typing->name = std::make_unique<TextState>(*typing->nameBuffer);
    typing->name->selectAll();
    typing->references = file->references.all();
    typing->problems.assign(file->problems.all().begin(), file->problems.all().end());
    servers.hold(number);
    if (host.usuallyInComments())
    {
        toggleInComments();
        return;
    }
    show();
}

std::vector<TextRange> Rename::placesToChange() const
{
    return typing->inComments ? together(typing->places, *typing->mentions) : typing->places;
}

// Has the text, and the cursor in it, as the name is now.
void Rename::show()
{
    Buffer& buffer = session.find(typing->file)->buffer;
    TextState& state = *typing->view();
    std::string name = typing->nameBuffer->text().text();
    std::vector<TextRange> places = placesToChange();
    typing->typedShown = static_cast<size_t>(
        std::ranges::lower_bound(places, typing->places[typing->typed].start, {}, &TextRange::start) - places.begin());
    buffer.endTrying();
    if (name != typing->oldName)
    {
        std::vector<Replacement> replacements;
        for (const TextRange& place : places)
        {
            replacements.push_back({place.start, place.end, name});
        }
        buffer.tryOut(state, std::move(replacements));
    }
    typing->shownName = name;
    typing->shown.clear();
    size_t shift = 0; // may go around, which is all right
    for (const TextRange& place : places)
    {
        typing->shown.push_back({place.start + shift, place.start + shift + name.size()});
        shift += name.size() - (place.end - place.start);
    }
    const Cursor& cursor = typing->name->primaryCursor();
    state.setSelection(typedPlace().start + cursor.anchor, typedPlace().start + cursor.head);
    tellChanged();
}

void Rename::tellChanged()
{
    ++changed;
    host.changed();
}

void Rename::stopAsking()
{
    ++round; // also for what a worker is doing
    search.stop();
    servers.cancel(std::exchange(typing->question, 0));
}

void Rename::edited()
{
    if (typing->nameBuffer->text().text() != typing->shownName)
    {
        stopAsking(); // it was another name
        typing->problem.clear();
    }
    show();
}

bool Rename::click(size_t offset, bool extend)
{
    TextRange place = typedPlace();
    if (!extend && (offset < place.start || offset > place.end))
    {
        return false;
    }
    typing->name->setCursor(std::clamp(offset, place.start, place.end) - place.start, extend);
    show();
    return true;
}

void Rename::toggleInComments()
{
    stopAsking();
    typing->problem.clear();
    typing->inComments = !typing->inComments;
    if (!typing->mentions)
    {
        const Highlighter& highlighter = session.find(typing->file)->highlighter;
        typing->mentions = highlighter.language() ? findNames(typing->text.text(), typing->oldName,
                                                              *highlighter.anotherLexer()).inComments
                                                  : std::vector<TextRange>();
    }
    show();
}

void Rename::update()
{
    if (!typing)
    {
        return;
    }
    FileSession::File* file = session.find(typing->file);
    bool isShown = file && (file->buffer.isTrying() || file->buffer.version() == typing->version);
    if (!isShown || !typing->view() || !servers.canRename(file->buffer))
    {
        cancel(); // there's another text, or nobody to ask
    }
}

void Rename::cancel()
{
    if (!typing)
    {
        return;
    }
    FileSession::File* file = session.find(typing->file);
    TextState* state = typing->view();
    size_t cursor = typing->cursor;
    uint64_t version = typing->version;
    endTyping();
    if (file && state && file->buffer.version() == version)
    {
        state->setCursor(cursor, false);
    }
    tellChanged();
}

// The text is what it was, unless somebody else has changed it.
void Rename::endTyping()
{
    stopAsking();
    if (FileSession::File* file = session.find(typing->file))
    {
        file->buffer.endTrying();
        if (file->buffer.version() == typing->version)
        {
            if (file->references.all().size() == typing->references.size())
            {
                file->references.set(std::move(typing->references));
            }
            file->problems.set(std::move(typing->problems));
        }
    }
    servers.release();
    typing.reset();
}

// --- Accepting it -----------------------------------------------------------------

void Rename::refuse(std::string why)
{
    typing->problem = std::move(why);
    tellChanged();
}

void Rename::accept()
{
    std::string newName = typing->nameBuffer->text().text();
    if (newName.empty() || newName == typing->oldName)
    {
        cancel();
        return;
    }
    stopAsking();
    typing->problem.clear();
    const Buffer& buffer = session.find(typing->file)->buffer;
    if (!typing->isLocal && servers.isIndexing(buffer))
    {
        refuse(stillIndexing);
        return;
    }
    typing->question = servers.rename(buffer, typing->places[typing->typed].start, newName,
                                      [this, newName, asked = round](const Result<LanguageServers::Renaming>& answer) {
                                          if (asked != round || !typing)
                                          {
                                              return;
                                          }
                                          typing->question = 0;
                                          answer ? answered(*answer, newName)
                                                 : refuse(sentence(answer.error().message));
                                      });
    typing->question == 0 ? cancel() : tellChanged();
}

void Rename::answered(const LanguageServers::Renaming& renaming, const std::string& newName)
{
    for (const lsp::FileEdits& file : renaming.files)
    {
        if (!folder.empty() && !isWithin(file.file, folder) && !file.edits.empty())
        {
            refuse(std::format("Also used outside the folder, in {}", pathText(file.file.filename())));
            return;
        }
    }
    // The server counts in lines, so the texts are needed to know the places.
    std::map<std::filesystem::path, buffer::Rope> open;
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        open[file->buffer.path()] = file->number == typing->file ? typing->text : file->buffer.text();
    }
    std::vector<FileChanges::Item> items;
    std::vector<lsp::FileEdits> closed;
    for (const lsp::FileEdits& file : renaming.files)
    {
        auto known = open.find(file.file);
        if (file.edits.empty())
        {
            continue;
        }
        known == open.end()
            ? closed.push_back(file)
            : items.push_back({file.file, rangesOf(file.edits, known->second, renaming.encoding)});
    }
    if (closed.empty())
    {
        addMentions(std::move(items), newName);
        return;
    }
    runInBackground([this, asked = round, items = std::move(items), closed = std::move(closed),
                     encoding = renaming.encoding, newName]() mutable -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        for (const lsp::FileEdits& file : closed)
        {
            Result<Document> document = loadDocument(file.file, 4);
            items.push_back({file.file, rangesOf(file.edits, document ? document->text : buffer::Rope(), encoding)});
        }
        return [this, asked, items = std::move(items), newName] {
            if (asked == round && typing)
            {
                addMentions(items, newName);
            }
        };
    });
}

NameSearch::What Rename::searchFor(const std::string& name, const FileSession::File& file) const
{
    std::map<std::filesystem::path, buffer::Rope> open;
    for (const std::unique_ptr<FileSession::File>& each : session.files())
    {
        open[each->buffer.path()] = each->buffer.text();
    }
    const Language* language = file.highlighter.language();
    return {.name = name,
            .folder = folder,
            .language = language ? language->name : "",
            .languages = languages,
            .open = std::move(open)};
}

// Those in comments and strings of all files, if they're to be renamed too.
void Rename::addMentions(std::vector<FileChanges::Item> items, const std::string& newName)
{
    const FileSession::File& file = *session.find(typing->file);
    auto add = [](std::vector<FileChanges::Item>& all, const std::filesystem::path& path,
                  const std::vector<TextRange>& places) {
        auto item = std::ranges::find(all, path, &FileChanges::Item::path);
        if (item != all.end())
        {
            item->places = together(item->places, places);
        }
        else if (!places.empty())
        {
            all.push_back({path, places});
        }
    };
    if (typing->inComments)
    {
        add(items, file.buffer.path(), *typing->mentions);
    }
    if (!typing->inComments || typing->isLocal || folder.empty())
    {
        confirm(std::move(items), newName);
        return;
    }
    search.start(searchFor(typing->oldName, file), [this, add, asked = round, items = std::move(items),
                                                    own = file.buffer.path(), newName](
                                                       const std::vector<NameSearch::Found>& found) mutable {
        if (asked != round || !typing)
        {
            return;
        }
        for (const NameSearch::Found& each : found)
        {
            if (each.file != own)
            {
                add(items, each.file, each.names.inComments);
            }
        }
        confirm(std::move(items), newName);
    });
}

void Rename::confirm(std::vector<FileChanges::Item> items, const std::string& newName)
{
    const std::filesystem::path own = session.find(typing->file)->buffer.path();
    if (std::ranges::any_of(items, [&](const FileChanges::Item& item) { return item.path != own; }))
    {
        size_t places = 0;
        for (const FileChanges::Item& item : items)
        {
            places += item.places.size();
        }
        uint64_t asked = round;
        bool isWanted = host.ask(std::format(
            "Rename '{}' to '{}' in {} in {}? Files that aren't open are changed on disk at once.", typing->oldName,
            newName, counted(places, "place", "places"), counted(items.size(), "file", "files")));
        if (!isWanted || asked != round || !typing)
        {
            return;
        }
    }
    Plan accepted = {
        .oldName = typing->oldName,
        .newName = newName,
        .isLocal = typing->isLocal,
        .items = std::move(items),
        .view = typing->view,
        .file = typing->file,
        .start = typing->places[typing->typed].start,
        .cursorInName = typing->name->primaryCursor().head,
    };
    endTyping();
    accepted.view()->setCursor(accepted.start, false);
    apply(std::move(accepted));
}

// --- Doing it ---------------------------------------------------------------------

// Looks at all files first, so that it's done in all of them or in none.
void Rename::apply(Plan accepted)
{
    plan = std::move(accepted);
    applying = true;
    host.withdraw(aboutMacros);
    std::vector<FileChanges::Item> closed;
    std::ranges::copy_if(plan->items, std::back_inserter(closed), [&](const FileChanges::Item& item) {
        return !openFileAt(session, item.path);
    });
    if (closed.empty())
    {
        applyChecked("");
        return;
    }
    session.changeOnDisk([this, closed = std::move(closed),
                          change = changeOf(plan->oldName, plan->newName)]() -> std::function<void()> {
        std::string problem;
        for (const FileChanges::Item& item : closed)
        {
            std::string name = pathText(item.path.filename());
            Result<bool> isSame = project::canChange(
                item.path, [&](std::string_view text) { return change(text, item.places).has_value(); });
            if (!isSame || !*isSame)
            {
                problem = std::format("{} has changed meanwhile", name);
                break;
            }
            if (!mayWrite(item.path))
            {
                problem = std::format("{} can't be written", name);
                break;
            }
        }
        return [this, problem] { applyChecked(problem); };
    });
}

void Rename::applyChecked(std::string problem)
{
    applying = false;
    FileChanges::Change change = changeOf(plan->oldName, plan->newName);
    for (const FileChanges::Item& item : plan->items)
    {
        FileSession::File* open = problem.empty() ? openFileAt(session, item.path) : nullptr;
        if (open && !change(open->buffer.text().text(), item.places))
        {
            problem = std::format("{} has changed meanwhile", pathText(item.path.filename()));
        }
    }
    if (!problem.empty())
    {
        plan.reset();
        session.showMessage("Nothing was renamed: " + problem, true);
        tellChanged();
        return;
    }
    std::vector<ReferenceList::Places> places;
    for (const FileChanges::Item& item : plan->items)
    {
        places.push_back({item.path, item.places});
    }
    host.renames(plan->oldName, plan->newName, places);
    changes.start(plan->items, std::move(change));
}

void Rename::finished(const FileChanges::Outcome& outcome)
{
    std::string files = counted(outcome.files, "file", "files");
    std::string message = outcome.isUndo
                              ? std::format("Took back the rename in {}", files)
                              : std::format("Renamed {} in {}", counted(outcome.places, "place", "places"), files);
    if (!outcome.isUndo)
    {
        // The cursor back to where it was in the name, unless the user has moved it.
        const FileSession::File* file = session.find(plan->file);
        TextState* state = plan->view();
        size_t start = plan->start;
        for (const FileChanges::Item& item : plan->items)
        {
            if (file && item.path == file->buffer.path())
            {
                size_t before = static_cast<size_t>(
                    std::ranges::lower_bound(item.places, plan->start, {}, &TextRange::start) - item.places.begin());
                start += before * (plan->newName.size() - plan->oldName.size());
            }
        }
        if (state && file && state->primaryCursor().head >= start &&
            state->primaryCursor().head <= start + plan->newName.size())
        {
            state->setCursor(start + std::min(plan->cursorInName, plan->newName.size()), false);
        }
    }
    host.done();
    tellChanged();
    session.showMessage(message + whatWasLeft(outcome), outcome.failed > 0);
    if (!outcome.isUndo && !plan->isLocal)
    {
        findMacros();
    }
}

void Rename::undo()
{
    if (isRunning())
    {
        session.showMessage(stillRenaming, true);
        return;
    }
    if (!changes.canUndo())
    {
        session.showMessage("There's no rename to undo");
        return;
    }
    cancel();
    search.stop();
    host.withdraw(aboutMacros);
    host.undoes();
    changes.undo();
}

// --- Macros -----------------------------------------------------------------------

// The server doesn't look into their definitions.
void Rename::findMacros()
{
    const FileSession::File* file = session.find(plan->file);
    if (!file || !file->highlighter.language())
    {
        return;
    }
    if (!folder.empty())
    {
        search.start(searchFor(plan->oldName, *file),
                     [this](const std::vector<NameSearch::Found>& found) { tellMacros(found); });
        return;
    }
    const buffer::Rope& text = file->buffer.text();
    NameSearch::Found found = {file->buffer.path(),
                               findNames(text.text(), plan->oldName, *file->highlighter.anotherLexer()), {}};
    for (const TextRange& range : found.names.inMacros)
    {
        found.inMacros.push_back({lsp::positionOf(text, range.start, lsp::PositionEncoding::Utf8),
                                  lsp::positionOf(text, range.end, lsp::PositionEncoding::Utf8)});
    }
    tellMacros({found});
}

void Rename::tellMacros(const std::vector<NameSearch::Found>& found)
{
    size_t macros = 0;
    ReferenceList::Content content = {
        .name = plan->oldName, .kind = ReferenceList::Kind::MacroDefinitions, .folder = folder, .references = {}};
    for (const NameSearch::Found& each : found)
    {
        macros += each.names.macros;
        for (const lsp::Range& range : each.inMacros)
        {
            content.references.push_back({each.file, range});
        }
    }
    if (macros == 0)
    {
        return;
    }
    host.notify({
        .about = aboutMacros,
        .text = std::format("'{}' is also in {}, where it wasn't renamed.", plan->oldName,
                            counted(macros, "macro definition", "macro definitions")),
        .buttons = {{.label = "Show", .command = "", .run = [this, content] { host.showPlaces(content); }}},
    });
}

} // namespace osmium::editor
