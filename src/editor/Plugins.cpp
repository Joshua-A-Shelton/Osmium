#include "editor/Plugins.h"

#include "core/File.h"
#include "core/Log.h"
#include "editor/SessionStore.h"
#include "editor/UserFiles.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>

namespace osmium::editor {

namespace {

constexpr int mostRestarts = 3;
constexpr std::chrono::minutes runsWell(10); // without a crash: then it counts from the start
constexpr std::chrono::seconds pingEvery(5); // while an answer is waited for
constexpr std::chrono::seconds longestPing(10);
constexpr std::chrono::milliseconds timeToEndAtExit(1500);
const std::string restartCommand = "plugins.restart";
const std::string hostNotice = "plugin host";

std::string noticeOf(std::string_view id)
{
    return std::format("plugin {}", id);
}

} // namespace

Plugins::Plugins(Host itsHost, Places itsPlaces, DotNetAdvice itsAdvice)
    : host(std::move(itsHost))
    , places(std::move(itsPlaces))
    , advice(std::move(itsAdvice))
    , alive(std::make_shared<bool>(true))
{}

Plugins::~Plugins()
{
    alive.reset();
    host.withdraw = [](const std::string&) {
    }; // what it's shown in may be gone
    stopHost();
    auto until = Clock::now() + timeToEndAtExit;
    for (const std::unique_ptr<PluginHost>& each : leaving)
    {
        each->waitForEnd(
            std::max(std::chrono::milliseconds(0), std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now())));
    }
}

// --- What there is ----------------------------------------------------------------

void Plugins::load()
{
    if (places.folder.empty())
    {
        return;
    }
    std::error_code error;
    std::filesystem::create_directories(places.folder, error);
    if (error)
    {
        logWarning("couldn't create {}: {}", pathText(places.folder), error.message());
    }
    readMemory();
    readFolder();
}

std::vector<std::filesystem::path> Plugins::foldersToWatch() const
{
    std::vector<std::filesystem::path> folders;
    if (!places.folder.empty())
    {
        folders.push_back(places.folder);
        for (const Plugin& plugin : plugins)
        {
            folders.push_back(places.folder / pathFromText(plugin.id));
        }
    }
    return folders;
}

void Plugins::foldersChanged(std::span<const std::filesystem::path> folders)
{
    std::vector<std::filesystem::path> own = foldersToWatch();
    if (std::ranges::any_of(folders, [&](const auto& folder) { return std::ranges::contains(own, folder); }))
    {
        readFolder();
    }
}

void Plugins::readFolder()
{
    std::vector<Plugin> found;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(places.folder, error), end; !error && entry != end;
         entry.increment(error))
    {
        std::error_code unknown;
        if (entry->is_directory(unknown) && !pathText(entry->path().filename()).starts_with('.'))
        {
            found.push_back(readPluginIn(entry->path()));
        }
    }
    std::ranges::sort(found, {}, &Plugin::id);

    std::vector<std::string> toTell; // whose problem is new
    for (const Plugin& plugin : found)
    {
        const Plugin* before = find(plugin.id);
        if (!plugin.problem.empty() && (!before || before->problem != plugin.problem))
        {
            toTell.push_back(plugin.id);
        }
    }
    for (Plugin& before : plugins)
    {
        auto now = std::ranges::find(found, before.id, &Plugin::id);
        if (now == found.end())
        {
            stopPlugin(before);
            host.withdraw(noticeOf(before.id));
            std::erase(askedFor, before.id); // it's new if it comes back
            continue;
        }
        if (now->problem.empty() && !before.problem.empty())
        {
            host.withdraw(noticeOf(before.id));
        }
        // What's running stays what it is, whatever its file says now.
        now->state = before.state;
        now->toRun = std::move(before.toRun);
        now->running = std::move(before.running);
    }
    plugins = std::move(found);
    for (Plugin& plugin : plugins)
    {
        if (std::ranges::contains(toTell, plugin.id))
        {
            host.notify({.about = noticeOf(plugin.id), .text = plugin.problem, .isError = true, .stays = true});
        }
        if (!plugin.description || !plugin.problem.empty())
        {
            stopPlugin(plugin);
        }
        else if (consentTo(plugin.id) == Consent::Unknown && !std::ranges::contains(askedFor, plugin.id))
        {
            askedFor.push_back(plugin.id);
            askFor(plugin);
        }
    }
    updateCommands();
    host.watch();
}

Plugins::Plugin Plugins::readPluginIn(const std::filesystem::path& folder) const
{
    Plugin plugin = {.id = pathText(folder.filename()), .description = {}, .problem = {}, .toRun = {}, .running = {}};
    auto off = [&](std::string_view why) {
        plugin.problem = std::format("The plugin \"{}\" stays off: {}.", plugin.id, why);
        return plugin;
    };
    std::vector<std::string> problems;
    std::optional<Json> json;
    std::error_code ignored;
    if (!std::filesystem::exists(folder / "plugin.json", ignored))
    {
        return plugin; // it may still be on its way here; and it's nothing without one
    }
    if (std::string why = wrongPluginName(plugin.id); !why.empty())
    {
        return off(why);
    }
    json = readUserFile(folder / "plugin.json", problems); // "plugin.json, line 3, ..."
    if (!json)
    {
        return off(problems.empty() ? "plugin.json can't be read" : problems.front());
    }
    std::string problem;
    std::vector<std::string> unknown;
    plugin.description = readPlugin(*json, plugin.id, problem, unknown);
    if (!plugin.description)
    {
        return off("plugin.json, " + problem);
    }
    plugin.description->folder = folder;
    if (plugin.description->api > pluginApi)
    {
        plugin.problem = std::format("The plugin \"{}\" was made for a newer version of Osmium, so it isn't started.",
                                     plugin.description->name);
        return plugin;
    }
    for (const std::string& field : unknown)
    {
        logInfo("{}: plugin.json has \"{}\", which this version of Osmium doesn't know", plugin.id, field);
    }
    return plugin;
}

void Plugins::updateCommands()
{
    std::vector<PluginCommand> list;
    auto add = [&](const Plugin& plugin) {
        for (const PluginCommand& command : plugin.description->commands)
        {
            list.push_back(command);
            list.back().title = std::format("{}: {}", plugin.description->name, command.title);
        }
    };
    for (const auto& [id, consent] : consents)
    {
        if (const Plugin* plugin = find(id); plugin && isOn(*plugin))
        {
            add(*plugin);
        }
    }
    if (list != itsCommands)
    {
        itsCommands = std::move(list);
        host.commandsChanged();
    }
}

Plugins::Plugin* Plugins::find(std::string_view id)
{
    auto found = std::ranges::find(plugins, id, &Plugin::id);
    return found != plugins.end() ? &*found : nullptr;
}

std::string Plugins::nameOf(std::string_view id) const
{
    auto found = std::ranges::find(plugins, id, &Plugin::id);
    return std::string(found != plugins.end() && found->description ? std::string_view(found->description->name) : id);
}

std::string Plugins::titleOf(std::string_view command) const
{
    auto found = std::ranges::find(itsCommands, command, &PluginCommand::name);
    return found != itsCommands.end() ? found->title : std::string(command);
}

bool Plugins::isOn(const Plugin& plugin) const
{
    return plugin.description && plugin.problem.empty() && plugin.state != State::Failed &&
           consentTo(plugin.id) == Consent::Allowed;
}

// --- Permission -------------------------------------------------------------------

// The file: [ { "plugin": "hello", "is": "allowed" }, ... ]
void Plugins::readMemory()
{
    consents.clear();
    std::error_code ignored;
    if (places.memory.empty() || !std::filesystem::exists(places.memory, ignored))
    {
        return;
    }
    std::vector<std::string> problems;
    std::optional<Json> json = readUserFile(places.memory, problems);
    for (const std::string& problem : problems)
    {
        logWarning("{}", problem);
    }
    for (const Json& entry : json && json->array() ? *json->array() : Json::Array())
    {
        const Json* plugin = entry.find("plugin");
        const Json* is = entry.find("is");
        if (plugin && plugin->string() && is && is->string())
        {
            Consent consent = *is->string() == "allowed"   ? Consent::Allowed
                              : *is->string() == "refused" ? Consent::Refused
                              : *is->string() == "crashes" ? Consent::Crashes
                                                           : Consent::Unknown;
            if (consent != Consent::Unknown)
            {
                consents.emplace_back(*plugin->string(), consent);
            }
        }
    }
}

void Plugins::saveMemory() const
{
    if (places.memory.empty())
    {
        return;
    }
    Json::Array list;
    for (const auto& [id, consent] : consents)
    {
        std::string_view is = consent == Consent::Allowed   ? "allowed"
                              : consent == Consent::Refused ? "refused"
                                                            : "crashes";
        list.push_back(Json(Json::Object{{"plugin", Json(id)}, {"is", Json(is)}}));
    }
    std::string text = Json(std::move(list)).write();
    std::array<std::string_view, 1> pieces = {text};
    Result<void> written = createPrivateFolder(places.memory.parent_path());
    if (written)
    {
        written = writeFile(places.memory, pieces);
    }
    if (!written)
    {
        logWarning("{}", written.error().message);
    }
}

Plugins::Consent Plugins::consentTo(std::string_view id) const
{
    auto found = std::ranges::find(consents, id, &std::pair<std::string, Consent>::first);
    return found != consents.end() ? found->second : Consent::Unknown;
}

void Plugins::setConsent(const std::string& id, Consent consent)
{
    readMemory(); // another Osmium may have been told something
    auto found = std::ranges::find(consents, id, &std::pair<std::string, Consent>::first);
    if (found != consents.end())
    {
        found->second = consent; // in its place
    }
    else
    {
        consents.emplace_back(id, consent);
    }
    saveMemory();
    updateCommands();
}

void Plugins::askFor(const Plugin& plugin)
{
    host.notify({
        .about = noticeOf(plugin.id),
        .text = std::format("The plugin \"{}\" is new. Plugins can do anything a program can, such as reading and "
                            "changing your files. Allow only what you trust.",
                            plugin.description->name),
        .buttons = {{"Allow", "", [this, id = plugin.id] { setConsent(id, Consent::Allowed); }},
                    {"Don't Allow", "", [this, id = plugin.id] { setConsent(id, Consent::Refused); }}},
    });
}

// --- Running commands -------------------------------------------------------------

void Plugins::run(std::string_view command)
{
    Plugin* plugin = find(command.substr(0, command.find('.')));
    if (!plugin || !std::ranges::contains(itsCommands, command, &PluginCommand::name))
    {
        return;
    }
    if (givenUp)
    {
        host.notify(*givenUp); // again: it may have been closed
        return;
    }
    if (plugin->state == State::Running)
    {
        runCommand(*plugin, std::string(command));
        return;
    }
    plugin->toRun.emplace_back(command);
    need(*plugin);
}

void Plugins::need(Plugin& plugin)
{
    if (plugin.state != State::Off)
    {
        return; // it's coming
    }
    plugin.state = State::Waiting;
    if (process)
    {
        startPlugin(plugin);
    }
    else if (!startAt)
    {
        startHost();
    }
}

// Asks the host. The answer comes only as long as it's this host.
template <class Then>
void Plugins::ask(std::string_view method, Json::Object parameters, Then then)
{
    if (unanswered++ == 0)
    {
        pingAt = host.now() + pingEvery;
    }
    process->request(method, std::move(parameters), [this, then](const Result<Json>& result) {
        if (--unanswered == 0)
        {
            pingAt.reset();
        }
        then(result);
    });
}

void Plugins::startPlugin(Plugin& plugin)
{
    plugin.state = State::Starting;
    Json::Array names;
    for (const PluginCommand& command : plugin.description->commands)
    {
        names.push_back(Json(command.name));
    }
    ask("plugin/start",
        {{"plugin", Json(plugin.id)},
         {"assembly", Json(pathText(plugin.description->folder / pathFromText(plugin.description->assembly)))},
         {"commands", Json(std::move(names))}},
        [this, id = plugin.id](const Result<Json>& result) {
            Plugin* started = find(id);
            if (!started || started->state != State::Starting)
            {
                return; // it went meanwhile
            }
            std::vector<std::string> toRun = std::exchange(started->toRun, {});
            if (!result)
            {
                started->state = State::Failed;
                host.notify({.about = noticeOf(id),
                             .text = std::format("The plugin \"{}\" couldn't be started: {}", nameOf(id),
                                                 result.error().message),
                             .isError = true,
                             .buttons = {{"Restart", restartCommand}}});
                updateCommands();
                return;
            }
            started->state = State::Running;
            for (const std::string& command : toRun)
            {
                runCommand(*started, command);
            }
        });
}

void Plugins::runCommand(Plugin& plugin, const std::string& command)
{
    plugin.running.push_back(command);
    ask("command/run", {{"plugin", Json(plugin.id)}, {"command", Json(command)}},
        [this, id = plugin.id, command](const Result<Json>& result) {
            if (Plugin* ran = find(id))
            {
                auto one = std::ranges::find(ran->running, command);
                if (one != ran->running.end())
                {
                    ran->running.erase(one);
                }
            }
            if (!result)
            {
                std::string title = titleOf(command);
                std::string name = nameOf(id);
                title = title.starts_with(name + ": ") ? title.substr(name.size() + 2) : title;
                host.notify(
                    {.about = "command " + command,
                     .text = std::format("\"{}\" of the plugin \"{}\" failed: {}", title, name, result.error().message),
                     .isError = true});
            }
        });
}

// It's no longer there, or no longer to be used.
void Plugins::stopPlugin(Plugin& plugin)
{
    plugin.toRun.clear();
    plugin.running.clear();
    State before = std::exchange(plugin.state, State::Off);
    if (process && (before == State::Starting || before == State::Running))
    {
        ask("plugin/stop", {{"plugin", Json(plugin.id)}}, [this](const Result<Json>&) {
            bool isUsed = std::ranges::any_of(plugins, [](const Plugin& other) {
                return other.state == State::Waiting || other.state == State::Starting || other.state == State::Running;
            });
            if (!isUsed)
            {
                // Not from here, as this is called by it.
                host.toMainThread([this, stillThere = std::weak_ptr(alive), alone = process.get()] {
                    if (!stillThere.expired() && process && process.get() == alone && unanswered == 0)
                    {
                        stopHost();
                    }
                });
            }
        });
    }
}

// --- The host ---------------------------------------------------------------------

void Plugins::startHost()
{
    startAt.reset();
    culprit.clear();
    Result<std::unique_ptr<PluginHost>> started = PluginHost::start(
        places.program,
        {
            .toMainThread = host.toMainThread,
            .notice =
                [this](const std::string& plugin, const std::string& text, bool isError) {
                    host.notify({.about = {}, .text = std::format("{}: {}", nameOf(plugin), text), .isError = isError});
                },
            .stuck =
                [this](const std::string& plugin, bool isStuck) {
                    std::string about = "stuck " + plugin;
                    if (isStuck)
                    {
                        host.notify({.about = about,
                                     .text = std::format("The plugin \"{}\" doesn't respond.", nameOf(plugin)),
                                     .isError = true,
                                     .buttons = {{"Restart", restartCommand}}});
                    }
                    else
                    {
                        host.withdraw(about);
                    }
                },
            .crashing = [this](const std::string& plugin) { culprit = plugin; },
            .ended = [this](PluginHost::End end, const std::string& reason) { hostEnded(end, reason); },
        });
    if (!started)
    {
        logError("{}", started.error().message);
        giveUp({.text = sentence(started.error().message), .isError = true});
        return;
    }
    process = std::move(*started);
    for (Plugin& plugin : plugins)
    {
        if (plugin.state == State::Waiting)
        {
            startPlugin(plugin);
        }
    }
}

void Plugins::stopHost()
{
    if (process)
    {
        process->stop();
        leaving.push_back(std::move(process));
    }
    unanswered = 0;
    pingAt.reset();
    pinged.reset();
    for (Plugin& plugin : plugins)
    {
        host.withdraw("stuck " + plugin.id);
    }
}

void Plugins::hostEnded(PluginHost::End end, const std::string& reason)
{
    if (end == PluginHost::End::Stopped)
    {
        // Not from here, as this is called by it.
        host.toMainThread([this, stillThere = std::weak_ptr(alive)] {
            if (!stillThere.expired())
            {
                std::erase_if(leaving, [](const auto& each) { return each->hasEnded(); });
            }
        });
        return;
    }
    if (end == PluginHost::End::Crashed)
    {
        crashed(reason);
        return;
    }
    logWarning("plugins can't run without .NET: {}", reason);
    auto needed = std::ranges::find_if(plugins, [](const Plugin& plugin) { return plugin.state == State::Starting; });
    std::string name = needed != plugins.end() ? nameOf(needed->id) : "";
    Notice notice = {.text = noDotNetText(name, advice), .isError = true};
    if (!advice.command.empty())
    {
        notice.buttons.push_back({"Copy Command", "", [this] { host.copy(advice.command); }});
    }
    else if (!advice.page.empty())
    {
        notice.buttons.push_back({advice.pageLabel, "", [this] { host.openPage(advice.page); }});
    }
    giveUp(std::move(notice));
}

// Until the user restarts it.
void Plugins::giveUp(Notice notice)
{
    process.reset();
    stopHost();
    startAt.reset();
    for (Plugin& plugin : plugins)
    {
        plugin.toRun.clear();
        plugin.running.clear();
        // What was needed is needed after a restart too.
        bool isNeeded = plugin.state == State::Starting || plugin.state == State::Running;
        plugin.state = isNeeded ? State::Waiting : plugin.state;
    }
    notice.about = hostNotice;
    notice.buttons.push_back({"Restart", restartCommand});
    givenUp = notice;
    host.notify(std::move(notice));
}

void Plugins::crashed(const std::string& reason)
{
    logError("the plugin host has crashed: {}", reason);
    // Whose fault it was: the host may have said so. If not, and only one
    // plugin was doing something, it was that one.
    std::string guilty = std::exchange(culprit, "");
    auto isBusy = [](const Plugin& plugin) {
        return plugin.state == State::Starting || !plugin.running.empty();
    };
    if (guilty.empty() && std::ranges::count_if(plugins, isBusy) == 1)
    {
        guilty = std::ranges::find_if(plugins, isBusy)->id;
    }
    Clock::time_point now = host.now();
    crashes = crashes > 0 && now - lastCrash < runsWell ? crashes + 1 : 1;
    lastCrash = now;

    if (crashes > mostRestarts && !find(guilty))
    {
        giveUp({.text = std::format("Plugins have crashed {} times, so they aren't started again. The log says more.",
                                    crashes),
                .isError = true});
        return;
    }
    process.reset();
    stopHost();
    std::vector<std::string> interrupted;
    bool isNeeded = false;
    for (Plugin& plugin : plugins)
    {
        for (const std::string& command : std::exchange(plugin.running, {}))
        {
            interrupted.push_back(command);
        }
        if (plugin.state == State::Starting || plugin.state == State::Running)
        {
            plugin.state = State::Waiting;
        }
    }
    if (crashes > mostRestarts)
    {
        Plugin& plugin = *find(guilty);
        plugin.state = State::Off;
        plugin.toRun.clear();
        host.notify(
            {.about = noticeOf(guilty),
             .text = std::format("The plugin \"{}\" has crashed {} times, so it's turned off. The log says more.",
                                 nameOf(guilty), crashes),
             .isError = true,
             .buttons = {{"Turn On", "", [this, guilty] { setConsent(guilty, Consent::Allowed); }}}});
        crashes = 0;
        setConsent(guilty, Consent::Crashes);
        std::erase_if(interrupted, [&](const std::string& command) { return command.starts_with(guilty + "."); });
    }
    isNeeded = std::ranges::contains(plugins, State::Waiting, &Plugin::state);
    if (isNeeded)
    {
        startAt = now + (crashes == 0 ? std::chrono::seconds(0) : std::chrono::seconds(1 << (crashes - 1)));
    }
    for (const std::string& command : interrupted)
    {
        host.notify({.about = "command " + command,
                     .text = std::format("\"{}\" was interrupted, as plugins have crashed. They are being restarted.",
                                         titleOf(command)),
                     .isError = true});
    }
}

void Plugins::restart()
{
    host.withdraw(hostNotice);
    givenUp.reset();
    crashes = 0;
    process ? stopHost() : startAt.reset();
    for (Plugin& plugin : plugins)
    {
        plugin.running.clear();
        plugin.toRun.clear();
        if (plugin.state == State::Failed)
        {
            host.withdraw(noticeOf(plugin.id));
            plugin.state = State::Waiting; // it was needed
        }
        else if (plugin.state != State::Off)
        {
            plugin.state = State::Waiting;
        }
    }
    readFolder();
    if (std::ranges::contains(plugins, State::Waiting, &Plugin::state))
    {
        startHost();
    }
}

// --- Later ------------------------------------------------------------------------

std::optional<Plugins::Clock::time_point> Plugins::dueAt() const
{
    if (startAt)
    {
        return startAt;
    }
    return pinged ? std::optional(*pinged + longestPing) : pingAt;
}

void Plugins::runDue()
{
    Clock::time_point now = host.now();
    if (startAt)
    {
        if (*startAt <= now)
        {
            startHost();
        }
        return;
    }
    if (!process)
    {
        return;
    }
    if (pinged && now >= *pinged + longestPing)
    {
        if (now < *pinged + 2 * longestPing)
        {
            crashed("it hasn't answered for 10 seconds");
            return;
        }
        pinged = now; // the computer slept, most likely: it gets its time again
    }
    if (!pinged && pingAt && *pingAt <= now)
    {
        pingAt.reset();
        pinged = now;
        process->request("ping", {}, [this](const Result<Json>&) {
            pinged.reset();
            if (unanswered > 0)
            {
                pingAt = host.now() + pingEvery;
            }
        });
    }
}

} // namespace osmium::editor
