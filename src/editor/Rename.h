#pragma once

// Gives a name another one, everywhere (spec §8.1). The new name is typed in the
// text itself: its places in that file change along, but only for the time being.
// Once it's accepted, the language server says what has to change in all files,
// and that's done as for Replace in Files.
//
// One name at a time, in one view of a file. That view passes on what's typed.

#include "buffer/Rope.h"
#include "core/Error.h"
#include "editor/Buffer.h"
#include "editor/FileChanges.h"
#include "editor/FileProblems.h"
#include "editor/FileSession.h"
#include "editor/LanguageServers.h"
#include "editor/Languages.h"
#include "editor/NameSearch.h"
#include "editor/Notices.h"
#include "editor/ReferenceList.h"
#include "editor/TextState.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

class Rename
{
public:
    struct Host
    {
        std::function<bool(const std::string& question)> ask; // blocks for the answer
        std::function<bool()> usuallyInComments; // the setting
        std::function<void()> changed; // the text, or what there is to see
        std::function<void()> done;    // the files are others now
        std::function<void(Notice)> notify;
        std::function<void(const std::string& about)> withdraw; // that notice isn't so any more
        std::function<void(ReferenceList::Content)> showPlaces;
        // Just before it's done, and before it's undone.
        std::function<void(const std::string& from, const std::string& to, const std::vector<ReferenceList::Places>&)>
            renames;
        std::function<void()> undoes;
        // As in FileChanges::Host.
        std::function<void(const std::filesystem::path& file, const std::vector<ReplacedText>& edits)>
            changedOnDisk = {};
    };
    // Where it's typed: the text's state in that view, or null once it's gone.
    using View = std::function<TextState*()>;

    Rename(Host host, NameSearch::Host searchHost, FileSession& session, LanguageServers& servers,
           const Languages& languages);
    Rename(const Rename&) = delete; // jobs refer back to it
    Rename& operator=(const Rename&) = delete;

    void setFolder(const std::filesystem::path& path) // that's open, or empty
    {
        folder = path;
    }

    // Lets the name at the cursor be typed, once the server has said where it is.
    void start(uint64_t file, View view);
    // The files or the servers may be others.
    void update();

    // --- While it's typed ---
    bool isTyping() const
    {
        return typing.has_value();
    }
    bool isTypingIn(const TextState& state) const
    {
        return typing && typing->view() == &state;
    }
    // The name by itself, to be edited. Then call edited().
    TextState& name()
    {
        return *typing->name;
    }
    void edited();
    // Puts the cursor there, if that's in the name.
    bool click(size_t offset, bool extend);
    void toggleInComments();
    bool isInComments() const
    {
        return typing->inComments;
    }
    const std::string& problem() const // why it can't be called that, or ""
    {
        return typing->problem;
    }
    std::span<const TextRange> places() const // in the text as it is, in order
    {
        return typing->shown;
    }
    TextRange typedPlace() const
    {
        return typing->shown[typing->typedShown];
    }
    uint64_t changeCount() const // another one if there's something else to see
    {
        return changed;
    }
    void accept();
    void cancel(); // the old name is back

    // --- Once it's accepted ---
    // Some files may be done and others not: it's no time to quit.
    bool isRunning() const
    {
        return applying || changes.isRunning();
    }
    void undo();

private:
    struct Typing
    {
        View view;
        uint64_t file;
        std::string oldName;
        buffer::Rope text; // with it
        uint64_t version;  // of that
        size_t cursor;     // where it was
        std::vector<TextRange> places; // in that text, that the server knows of
        size_t typed;                  // which one of them it's typed at
        std::optional<std::vector<TextRange>> mentions; // the same in comments and strings; once they're needed
        bool isLocal; // to a function
        bool inComments;
        std::unique_ptr<Buffer> nameBuffer;
        std::unique_ptr<TextState> name;
        std::string shownName; // that's in the text now
        std::vector<TextRange> shown;
        size_t typedShown = 0;
        std::string problem = {};
        LanguageServers::Question question = 0; // whether it can be called that
        // What edits have moved, as it was.
        std::vector<TextRange> references = {};
        std::vector<Problem> problems = {};
    };
    // What's to be done with the new name.
    struct Plan
    {
        std::string oldName;
        std::string newName;
        bool isLocal;
        std::vector<FileChanges::Item> items;
        // To put the cursor back.
        View view;
        uint64_t file;
        size_t start;        // of the place where it was typed
        size_t cursorInName;
    };

    void begin(uint64_t file, View view, std::vector<TextRange> places, size_t typed, bool isLocal);
    std::vector<TextRange> placesToChange() const; // with the mentions, if they count
    void show();
    void tellChanged();
    void stopAsking();
    void endTyping();
    void refuse(std::string why);
    void answered(const LanguageServers::Renaming& renaming, const std::string& newName);
    void addMentions(std::vector<FileChanges::Item> items, const std::string& newName);
    void confirm(std::vector<FileChanges::Item> items, const std::string& newName);
    void apply(Plan accepted);
    void applyChecked(std::string problem);
    void finished(const FileChanges::Outcome& outcome);
    void findMacros();
    void tellMacros(const std::vector<NameSearch::Found>& found);
    NameSearch::What searchFor(const std::string& name, const FileSession::File& file) const;

    Host host;
    std::function<void(FileSession::Job)> runInBackground;
    FileSession& session;
    LanguageServers& servers;
    const Languages& languages;
    std::filesystem::path folder;
    LanguageServers::Question question = 0; // where the name is
    std::optional<Typing> typing;
    uint64_t changed = 0;
    uint64_t round = 0; // answers from before don't count
    std::optional<Plan> plan;
    bool applying = false; // it's being checked
    FileChanges changes;
    NameSearch search;
};

} // namespace osmium::editor
