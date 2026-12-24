#include "editor/LanguageServers.h"

#include "core/File.h"
#include "core/Log.h"

#include <algorithm>
#include <format>
#include <utility>

namespace osmium::editor {

namespace {

constexpr size_t largestFile = 5 * 1024 * 1024; // that a server is given
constexpr int mostRestarts = 3;                 // after 1, 2 and 4 seconds
constexpr std::chrono::minutes runsWell(10);    // without a crash: the count starts again
constexpr std::chrono::seconds timeToEnd(3);
constexpr std::chrono::milliseconds timeToEndAtExit(300); // for all together

const std::string restartCommand = "servers.restart";

bool isClangd(const ServerCommand& command)
{
    std::string name = pathText(pathFromText(command.program).filename());
    return name.starts_with("clangd"); // "clangd-18", "clangd.exe"
}

// Two files' names as the system sees them.
bool isSame(const std::filesystem::path& a, const std::filesystem::path& b)
{
#if defined(_WIN32)
    return fitsPattern(pathText(a), pathText(b)); // without regard to capitals; names can't have a *
#else
    return a == b;
#endif
}

} // namespace

LanguageServers::LanguageServers(Host serversHost, FileSession& files, Languages& known)
    : host(std::move(serversHost)), session(files), languages(known)
{
}

LanguageServers::~LanguageServers()
{
    for (const std::unique_ptr<Server>& server : servers)
    {
        end(*server);
    }
    // They may have something to finish, such as writing an index.
    auto until = Clock::now() + timeToEndAtExit;
    for (const Leaving& each : leaving)
    {
        each.client->waitForEnd(std::max(std::chrono::milliseconds(0),
                                         std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now())));
    }
}

// --- What they go by --------------------------------------------------------------

void LanguageServers::setFolder(const std::filesystem::path& newFolder)
{
    if (newFolder == folder)
    {
        return;
    }
    for (const std::unique_ptr<Server>& server : servers)
    {
        end(*server);
    }
    servers.clear();
    folder = newFolder;
    ++folderRound;
    flags.reset();
    looking = false;
    lookAgain = false;
    host.watch();
}

void LanguageServers::setEnabled(bool on)
{
    if (std::exchange(enabled, on) != on)
    {
        if (!on)
        {
            for (const std::unique_ptr<Server>& server : servers)
            {
                end(*server);
            }
            servers.clear();
        }
        update();
    }
}

void LanguageServers::setBuildFolder(const std::filesystem::path& chosen)
{
    if (std::exchange(chosenBuildFolder, chosen) != chosen)
    {
        update(); // which starts clangd again, if it's another one
    }
}

std::filesystem::path LanguageServers::buildFolder() const
{
    if (!chosenBuildFolder.empty())
    {
        return (folder / chosenBuildFolder).lexically_normal();
    }
    return flags ? flags->folder : std::filesystem::path();
}

// --- Files ------------------------------------------------------------------------

LanguageServers::Server* LanguageServers::serverFor(const FileSession::File& file)
{
    std::shared_ptr<const Language> language = enabled ? languages.languageFor(file.buffer.path()) : nullptr;
    if (!language || !language->server || file.buffer.path().empty())
    {
        return nullptr;
    }
    auto found = std::ranges::find(servers, language->name, [](const auto& server) { return server->language; });
    if (found == servers.end())
    {
        servers.push_back(std::make_unique<Server>(Server{.language = language->name, .command = *language->server}));
        found = servers.end() - 1;
    }
    Server& server = **found;
    if (server.command != *language->server) // the user has changed it
    {
        end(server);
        server = {.language = language->name, .command = *language->server};
    }
    return &server;
}

void LanguageServers::update()
{
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        updateFile(*file);
    }
    std::erase_if(given, [&](const auto& entry) {
        const auto& [number, what] = entry;
        if (session.find(number))
        {
            return false;
        }
        Server* server = find(what.server);
        if (server && server->client->isReady())
        {
            server->client->closed(what.path);
        }
        return true;
    });
}

void LanguageServers::updateFile(FileSession::File& file)
{
    Server* server = serverFor(file);
    ServerText& text = file.serverText;
    if (text.server() == 0 && server && file.buffer.text().size() > largestFile)
    {
        if (tooLarge.insert(file.number).second)
        {
            host.tell(std::format("{} is too large for the language server: it won't look for errors",
                                  pathText(file.buffer.path().filename())));
        }
        return;
    }
    if (server && isClangd(server->command) && server->client && knowsFlags() && server->buildFolder != buildFolder())
    {
        end(*server);
    }
    if (server && !server->client && !server->startAt && !server->givenUp)
    {
        start(*server);
    }
    if (text.server() != 0 && (!server || server->number != text.server() || server->givenUp || text.path() != file.buffer.path()))
    {
        // It's another language's now, or has another name; or that server is
        // gone, and then what it reported stays until the next one does.
        if (Server* before = find(text.server()); before && before->client->isReady())
        {
            before->client->closed(text.path());
        }
        bool isReplaced = server && !server->givenUp;
        text.stop();
        given.erase(file.number);
        if (!isReplaced)
        {
            file.problems.set({});
        }
    }
    if (!server || !server->client || !server->client->isReady())
    {
        return;
    }
    if (text.server() == 0)
    {
        text.start(server->number, server->client->capabilities(), ++lastVersion);
        given[file.number] = {server->number, text.path()};
        server->client->opened(text.path(), server->language, text.version(), file.buffer.text().text());
    }
    else if (text.hasChanges())
    {
        std::vector<lsp::TextChange> changes = text.take(++lastVersion);
        server->client->changed(text.path(), text.version(), changes);
    }
}

void LanguageServers::saved(const std::filesystem::path& path)
{
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        Server* server = file->buffer.path() == path ? find(file->serverText.server()) : nullptr;
        if (server && server->client->isReady())
        {
            updateFile(*file); // what's saved is known then
            server->client->saved(path);
        }
    }
}

void LanguageServers::received(uint64_t number, lsp::PublishedDiagnostics published)
{
    for (const std::unique_ptr<FileSession::File>& file : session.files())
    {
        const ServerText& text = file->serverText;
        if (text.server() != number || !isSame(text.path(), published.file))
        {
            continue;
        }
        // If it has been edited since, there will be others.
        if (text.hasChanges() || (published.version && *published.version != text.version()))
        {
            return;
        }
        lsp::PositionEncoding encoding = find(number)->client->capabilities().encoding;
        const buffer::Rope& rope = file->buffer.text();
        std::vector<Problem> problems;
        for (lsp::Diagnostic& diagnostic : published.diagnostics)
        {
            problems.push_back({
                .range = {lsp::offsetOf(rope, diagnostic.range.start, encoding),
                          lsp::offsetOf(rope, diagnostic.range.end, encoding)},
                .severity = diagnostic.severity,
                .message = std::move(diagnostic.message),
                .source = std::move(diagnostic.source),
            });
        }
        file->problems.set(std::move(problems));
        host.changed();
        return;
    }
}

// --- Servers ----------------------------------------------------------------------

LanguageServers::Server* LanguageServers::find(uint64_t number)
{
    auto found = std::ranges::find_if(
        servers, [&](const auto& server) { return server->client && server->number == number; });
    return found != servers.end() ? found->get() : nullptr;
}

void LanguageServers::start(Server& server)
{
    platform::ProcessCommand command = {server.command.program, server.command.arguments, folder};
    if (isClangd(server.command))
    {
        if (!knowsFlags())
        {
            if (!looking) // which leads back here
            {
                lookForFlags();
            }
            return;
        }
        server.buildFolder = buildFolder();
        constexpr std::string_view option = "--compile-commands-dir=";
        bool hasOwn = std::ranges::any_of(command.arguments, [&](const std::string& a) { return a.starts_with(option); });
        if (!server.buildFolder.empty() && !hasOwn)
        {
            command.arguments.push_back(std::string(option) + pathText(server.buildFolder));
        }
    }
    server.startAt.reset();
    server.number = ++lastNumber;
    uint64_t number = server.number;
    std::string name = pathText(pathFromText(server.command.program).filename());
    Result<std::unique_ptr<lsp::Client>> client = lsp::Client::start(
        command, folder,
        {
            .toMainThread = host.toMainThread,
            .ready = [this] { update(); },
            .diagnostics =
                [this, number](lsp::PublishedDiagnostics published) {
                    if (find(number))
                    {
                        received(number, std::move(published));
                    }
                },
            .message =
                [this, name](lsp::Severity severity, const std::string& text) {
                    if (severity <= lsp::Severity::Warning)
                    {
                        host.notify({.about = "message of " + name, .text = std::format("{}: {}", name, text),
                                     .isError = severity == lsp::Severity::Error});
                    }
                },
            .ended =
                [this, number](const std::string& reason) {
                    auto left = std::ranges::find(leaving, number, &Leaving::number);
                    left != leaving.end() ? void(leaving.erase(left)) : crashed(number, reason);
                },
        });
    if (client)
    {
        server.client = std::move(*client);
        host.withdraw("server of " + server.language);
        return;
    }
    logError("{}", client.error().message);
    if (client.error().code != ErrorCode::NotFound)
    {
        giveUp(server, {.text = sentence(client.error().message), .isError = true});
        return;
    }
    std::string advice = isClangd(server.command)
                             ? "It finds errors in C and C++. Install it (it's part of LLVM: clangd.llvm.org), then "
                               "choose Restart."
                             : std::format("Install it, or correct \"server\" in the language's file ({}), then "
                                           "choose Restart.",
                                           server.language);
    giveUp(server, {.text = std::format("{} wasn't found. {}", name, advice)});
}

void LanguageServers::giveUp(Server& server, Notice notice)
{
    server.givenUp = true;
    server.client.reset();
    notice.about = "server of " + server.language;
    notice.buttons = {{"Restart", restartCommand}};
    host.notify(std::move(notice));
}

void LanguageServers::crashed(uint64_t number, const std::string& reason)
{
    Server* server = find(number);
    if (!server)
    {
        return;
    }
    std::string name = pathText(pathFromText(server->command.program).filename());
    logError("{} has stopped: {}", name, reason);
    server->client.reset();
    Clock::time_point now = host.now();
    server->crashes = server->crashes > 0 && now - server->lastCrash < runsWell ? server->crashes + 1 : 1;
    server->lastCrash = now;
    if (server->crashes > mostRestarts)
    {
        giveUp(*server, {.text = std::format("{} has crashed {} times, so it isn't started again. The log says more.",
                                             name, server->crashes),
                         .isError = true});
        update(); // what it reported goes
        host.changed();
        return;
    }
    server->startAt = now + std::chrono::seconds(1 << (server->crashes - 1));
}

void LanguageServers::end(Server& server)
{
    server.startAt.reset();
    if (server.client)
    {
        server.client->stop();
        leaving.push_back({std::move(server.client), server.number, host.now() + timeToEnd});
    }
}

void LanguageServers::restart()
{
    for (const std::unique_ptr<Server>& server : servers)
    {
        end(*server);
        server->givenUp = false;
        server->crashes = 0;
        host.withdraw("server of " + server->language);
    }
    if (!folder.empty())
    {
        flags.reset(); // another build folder may be there now
    }
    update();
}

std::optional<LanguageServers::Clock::time_point> LanguageServers::dueAt() const
{
    std::optional<Clock::time_point> first;
    auto add = [&](std::optional<Clock::time_point> due) { first = due && (!first || *due < *first) ? due : first; };
    for (const std::unique_ptr<Server>& server : servers)
    {
        add(server->startAt);
    }
    for (const Leaving& each : leaving)
    {
        add(each.until);
    }
    return first;
}

void LanguageServers::runDue()
{
    Clock::time_point now = host.now();
    std::erase_if(leaving, [&](const Leaving& each) { return each.until <= now; }); // which ends them for sure
    for (const std::unique_ptr<Server>& server : servers)
    {
        if (server->startAt && *server->startAt <= now)
        {
            server->startAt.reset();
        }
    }
    update(); // starts them, if there's still a file for them
}

// --- Compiler flags ---------------------------------------------------------------

std::vector<std::filesystem::path> LanguageServers::foldersToWatch() const
{
    return flags ? flags->toWatch : std::vector<std::filesystem::path>();
}

void LanguageServers::foldersChanged(std::span<const std::filesystem::path> folders)
{
    if (flags && std::ranges::any_of(folders, [&](const auto& f) { return std::ranges::contains(flags->toWatch, f); }))
    {
        lookForFlags();
    }
}

void LanguageServers::lookForFlags()
{
    if (looking)
    {
        lookAgain = true;
        return;
    }
    looking = true;
    host.runInBackground([this, project = folder, round = folderRound]() -> std::function<void()> {
        // On a worker: `this` is only passed along, not used.
        auto found = std::make_shared<project::CompileCommands>(project::findCompileCommands(project));
        return [this, round, found] {
            if (round == folderRound)
            {
                looking = false;
                flagsFound(std::move(*found));
            }
        };
    });
}

void LanguageServers::flagsFound(project::CompileCommands found)
{
    if (std::exchange(lookAgain, false))
    {
        lookForFlags();
    }
    bool isFirst = !flags;
    std::filesystem::path before = buildFolder();
    if (found.folder.empty() && !isFirst)
    {
        found.folder = flags->folder; // it's gone, but clangd has read it
    }
    bool watchesOthers = isFirst || found.toWatch != flags->toWatch;
    flags = std::move(found);
    if (watchesOthers)
    {
        host.watch();
    }
    auto clangd = std::ranges::find_if(servers, [](const auto& server) { return isClangd(server->command); });
    if (clangd == servers.end())
    {
        return;
    }
    if (buildFolder().empty() && isFirst && flags->usesCMake)
    {
        host.notify({.about = "compiler flags",
                     .text = "clangd doesn't know how this project is compiled, so it will report errors that aren't "
                             "there. Configure it with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON: it's noticed then.",
                     .stays = true});
    }
    else if (!isFirst && buildFolder() != before && (*clangd)->client)
    {
        host.withdraw("compiler flags");
        host.notify({.about = "build folder",
                     .text = std::format("clangd now uses the compiler flags from {}",
                                         pathText(buildFolder().lexically_relative(folder)))});
    }
    update();
}

} // namespace osmium::editor
