#pragma once

// The language servers that run (spec §8.1): starts one with the first file
// of its language, keeps it informed of every open file and edit, puts the
// problems it reports with the files (FileProblems), and starts it again if
// it crashes. One server is one lsp::Client; there's at most one a language.
//
// clangd also needs the project's compiler flags: which build folder has the
// latest is looked up here, and clangd is started again when that changes.
//
// Everything runs on the main thread, except the jobs.

#include "editor/FileSession.h"
#include "editor/Languages.h"
#include "editor/Notices.h"
#include "editor/Suggestion.h"
#include "lsp/Client.h"
#include "project/CompileCommands.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace osmium::editor {

class LanguageServers
{
public:
    using Clock = std::chrono::steady_clock;

    struct Host
    {
        std::function<void(std::function<void()>)> toMainThread; // from any thread
        std::function<void(FileSession::Job)> runInBackground;
        std::function<Clock::time_point()> now; // for tests
        std::function<void()> changed; // there are other problems
        std::function<void()> watch;   // foldersToWatch() may be different now
        std::function<void(const std::string& message)> tell; // in the status line
        std::function<void(Notice)> notify;
        std::function<void(const std::string& about)> withdraw; // that notice isn't so any more
        std::function<void()> indexed = {}; // a server knows the whole project now, or has ended; may be null
    };
    // Both must outlive it, and whatever its jobs return.
    LanguageServers(Host host, FileSession& session, Languages& languages);
    ~LanguageServers(); // ends all servers
    LanguageServers(const LanguageServers&) = delete;
    LanguageServers& operator=(const LanguageServers&) = delete;

    // --- What they go by ---
    void setFolder(const std::filesystem::path& folder); // that's open; ends the servers of the one before
    void setEnabled(bool on);
    // The folder with compile_commands.json, relative to the one that's open;
    // empty for the one that was written last.
    void setBuildFolder(const std::filesystem::path& folder);

    // After anything that may have changed a text, a name or a language.
    void update();
    void saved(const std::filesystem::path& file);
    // Ends all servers and starts them again, those that were given up too.
    void restart();

    // --- Questions about a place in an open file ---
    // Each returns a number for cancel(), or 0 if there's no server that could
    // answer. The answer comes later; not at all if it's cancelled or the
    // server ends. The text may have been edited until then.
    using Question = uint64_t;
    struct Definition
    {
        std::filesystem::path file; // which needn't be open
        lsp::Position at;
        lsp::PositionEncoding encoding;
    };
    // Where the name there is defined, or if that's there, declared.
    Question findDefinition(const Buffer& buffer, size_t offset,
                            std::function<void(std::vector<Definition> found)> answer);
    // What overrides the function there, or is derived from the class.
    Question findImplementations(const Buffer& buffer, size_t offset,
                                 std::function<void(std::vector<Definition> found)> answer);
    struct Reference
    {
        enum class Kind
        {
            Use,
            Declaration,
            Definition,
            Overriding, // is declared or defined there: the server doesn't say which
        };
        std::filesystem::path file; // which needn't be open
        lsp::Range range;
        Kind kind = Kind::Use;
    };
    struct References
    {
        std::vector<Reference> found;
        lsp::PositionEncoding encoding = lsp::PositionEncoding::Utf8;
        bool isCut = false; // there are more
    };
    // Where the name there is used, declared and defined.
    Question findReferences(const Buffer& buffer, size_t offset, std::function<void(References)> answer);
    // Whether the file's server is still getting to know the project: until
    // then, it only knows the uses in some files.
    bool isIndexing(const Buffer& buffer);

    struct Renaming
    {
        std::vector<lsp::FileEdits> files;
        lsp::PositionEncoding encoding = lsp::PositionEncoding::Utf8;
    };
    // What would have to change for the name there to become another one. The
    // error is why it can't. `offset` is in the text that the server has: see
    // hold().
    Question rename(const Buffer& buffer, size_t offset, const std::string& name,
                    std::function<void(Result<Renaming>)> answer);
    // Whether the name there only exists within one function.
    Question findIfLocal(const Buffer& buffer, size_t offset, std::function<void(bool isLocal)> answer);
    // Edits to this file aren't passed on until release(): they're not meant
    // to last. One file at a time.
    void hold(uint64_t file);
    void release();
    bool canRename(const Buffer& buffer); // whether its server is there, and could

    struct Hover
    {
        std::string text; // Markdown
        TextRange range;  // of the name, in the text as it was
    };
    Question hover(const Buffer& buffer, size_t offset, std::function<void(std::optional<Hover>)> answer);
    Question suggest(const Buffer& buffer, size_t offset, std::function<void(std::vector<Suggestion>)> answer);
    void cancel(Question question);
    // After which characters, besides those of words, to ask for suggestions.
    std::string suggestionStarters(const Buffer& buffer);

    std::vector<std::filesystem::path> foldersToWatch() const;
    void foldersChanged(std::span<const std::filesystem::path> folders);

    // When to call runDue(): a server is to be started again. Nothing if
    // there's nothing to do.
    std::optional<Clock::time_point> dueAt() const;
    void runDue();

private:
    struct Server
    {
        std::string language;
        ServerCommand command;
        std::unique_ptr<lsp::Client> client; // null if it doesn't run
        uint64_t number = 0;                 // of the client; never used again
        std::filesystem::path buildFolder;   // it was started with
        int crashes = 0;                     // since it last ran well
        Clock::time_point lastCrash;
        std::optional<Clock::time_point> startAt; // after a crash
        bool givenUp = false; // it crashes, or isn't there
        bool wasReady = false; // this client
        bool raisesLimits = true; // clangd's; a very old one doesn't know how
        bool isIndexing = false;
    };

    void updateFile(FileSession::File& file);
    Server* serverFor(const FileSession::File& file); // one that's to have this file; or null
    void start(Server& server);
    void crashed(uint64_t number, const std::string& reason);
    void giveUp(Server& server, Notice notice);
    void end(Server& server); // without waiting for it
    void received(uint64_t number, lsp::PublishedDiagnostics published);
    Server* find(uint64_t number); // null if it's gone
    FileSession::File* fileOf(const Buffer& buffer);
    // The one that has the file, with its text as it is now; or null.
    Server* askable(FileSession::File* file);
    // Asks, under this number. The answer gets null if something went wrong,
    // unless it takes a Result.
    void ask(Question question, Server& server, const FileSession::File& file, std::string_view method, size_t offset,
             std::function<void(const Json& result)> answer, Json::Object more = {});
    void askWithErrors(Question question, Server& server, const FileSession::File& file, std::string_view method,
                       size_t offset, Json::Object more, std::function<void(const Result<Json>& result)> answer);
    void indexingEnded(Server& server);
    void lookForFlags();
    void flagsFound(project::CompileCommands found);
    std::filesystem::path buildFolder() const; // to use now
    bool knowsFlags() const // whether buildFolder() is known
    {
        return folder.empty() || !chosenBuildFolder.empty() || flags.has_value();
    }

    Host host;
    FileSession& session;
    Languages& languages;
    std::filesystem::path folder; // empty: none is open
    bool enabled = true;
    std::filesystem::path chosenBuildFolder;

    std::vector<std::unique_ptr<Server>> servers;
    uint64_t lastNumber = 0;
    int64_t lastVersion = 0;
    // The files servers have, by the file's number, for when one is closed.
    struct Given
    {
        uint64_t server;
        std::filesystem::path path;
    };
    std::map<uint64_t, Given> given;
    std::set<uint64_t> tooLarge; // files, that this was said of
    struct Held // see hold()
    {
        uint64_t file;
        buffer::Rope text; // that the server has
        uint64_t version;  // of that
    };
    std::optional<Held> held;

    struct Asked
    {
        uint64_t server;
        int64_t number; // the client's
    };
    std::map<Question, Asked> questions; // that weren't answered yet
    Question lastQuestion = 0;

    // Clients that were told to end, and by when they have to.
    struct Leaving
    {
        std::unique_ptr<lsp::Client> client;
        uint64_t number;
        Clock::time_point until;
    };
    std::vector<Leaving> leaving;

    std::optional<project::CompileCommands> flags; // once they were looked for
    bool looking = false;
    bool lookAgain = false;
    uint64_t folderRound = 0; // another one for each folder: what's found late is of no use
};

} // namespace osmium::editor
