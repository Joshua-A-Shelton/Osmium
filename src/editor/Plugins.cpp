#include "editor/Plugins.h"

#include "core/File.h"
#include "core/Log.h"
#include "editor/Commands.h"
#include "editor/SessionStore.h"
#include "editor/UserFiles.h"

#include <algorithm>
#include <array>
#include <ctime>
#include <format>
#include <iterator>

namespace osmium::editor {

namespace {

constexpr int mostRestarts = 3;
constexpr std::chrono::minutes runsWell(10); // without a crash: then it counts from the start
constexpr std::chrono::seconds pingEvery(5); // while an answer is waited for
constexpr std::chrono::seconds longestPing(10);
constexpr std::chrono::milliseconds timeToEndAtExit(1500);
constexpr std::chrono::milliseconds quietAfterBuild(500); // in a folder, before its plugin is loaded anew
const std::string restartCommand = "plugins.restart";
const std::string hostNotice = "plugin host";

std::string noticeOf(std::string_view id)
{
    return std::format("plugin {}", id);
}

std::string doubleNotice(std::string_view id)
{
    return std::format("second plugin {}", id);
}

std::string crashText(std::string_view name, int times)
{
    return std::format("The plugin \"{}\" has crashed {} times, so it's turned off. The log says more.", name, times);
}

bool isThere(const std::filesystem::path& path)
{
    std::error_code ignored;
    return std::filesystem::exists(path, ignored);
}

// The names, sizes and times of a folder's files.
std::string filesIn(const std::filesystem::path& folder)
{
    std::vector<std::string> files;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end; entry.increment(error))
    {
        std::error_code unknown;
        if (entry->is_regular_file(unknown))
        {
            files.push_back(std::format("{} {} {}\n", pathText(entry->path().filename()), entry->file_size(unknown),
                                        entry->last_write_time(unknown).time_since_epoch().count()));
        }
    }
    std::ranges::sort(files);
    std::string all;
    for (const std::string& file : files)
    {
        all += file;
    }
    return all;
}

std::string timeOfDay()
{
    std::time_t now = std::time(nullptr);
    std::tm local = {};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    return std::format("{:02}:{:02}", local.tm_hour, local.tm_min);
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
    // What these are shown in may be gone.
    host.withdraw = [](const std::string&) {
    };
    host.changed = [] {
    };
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
    std::error_code error;
    if (!places.folder.empty())
    {
        std::filesystem::create_directories(places.folder, error);
    }
    if (error)
    {
        logWarning("couldn't create {}: {}", pathText(places.folder), error.message());
    }
    readMemory();
    readFolder();
    if (itsSettings.empty())
    {
        host.settingsChanged(); // now it's known that there are none
    }
}

std::vector<std::filesystem::path> Plugins::foldersToWatch() const
{
    std::vector<std::filesystem::path> folders;
    if (!places.folder.empty())
    {
        folders.push_back(places.folder);
    }
    for (const std::vector<Plugin>* list : {&plugins, &doubles})
    {
        for (const Plugin& plugin : *list)
        {
            // Of one that's gone, what's there of the way to it.
            std::filesystem::path folder = plugin.folder;
            while (plugin.inDevelopment && !isThere(folder) && folder.has_relative_path())
            {
                folder = folder.parent_path();
            }
            folders.push_back(std::move(folder));
        }
    }
    return folders;
}

void Plugins::foldersChanged(std::span<const std::filesystem::path> folders)
{
    bool isInstalled = false;
    for (const std::filesystem::path& folder : folders)
    {
        isInstalled = isInstalled || (!places.folder.empty() && folder == places.folder);
        for (const Plugin& plugin : plugins)
        {
            isInstalled = isInstalled || (!plugin.inDevelopment && plugin.folder == folder);
        }
        isInstalled = isInstalled || std::ranges::contains(doubles, folder, &Plugin::folder);
        for (Plugin& plugin : plugins)
        {
            // Its folder may just have been made, in one that was watched for that.
            if (plugin.inDevelopment && (plugin.folder == folder || (plugin.isGone && isWithin(plugin.folder, folder))))
            {
                plugin.reloadAt = host.now() + quietAfterBuild;
            }
        }
    }
    if (isInstalled)
    {
        readFolder();
    }
}

// Adds those in development to what's found, instead of others of that name.
void Plugins::readDevelopment(std::vector<Plugin>& found, const std::vector<std::string>& again)
{
    std::vector<Plugin> before = std::exchange(doubles, {});
    for (const Known& entry : consents)
    {
        if (entry.folder.empty())
        {
            continue;
        }
        if (auto same = std::ranges::find(found, entry.id, &Plugin::id);
            same != found.end() && !same->description && same->problem.empty())
        {
            found.erase(same); // there's nothing in it
        }
        else if (same != found.end())
        {
            same->problem = std::format("The plugin \"{}\" stays off: one in development has the same name.",
                                        same->description ? same->description->name : same->id);
            if (!std::ranges::contains(before, same->folder, &Plugin::folder))
            {
                host.notify({.about = doubleNotice(entry.id), .text = same->problem, .isError = true, .stays = true});
            }
            doubles.push_back(std::move(*same));
            found.erase(same);
        }
        const Plugin* known = find(entry.id);
        if (known && known->inDevelopment && !std::ranges::contains(again, entry.id))
        {
            found.push_back(*known);
            continue;
        }
        Plugin plugin = readPluginIn(entry.folder, entry.id, true);
        if (plugin.isGone && known && known->inDevelopment)
        {
            std::string problem = std::exchange(plugin.problem, {});
            plugin = *known; // its code may still run
            plugin.problem = std::move(problem);
            plugin.isGone = true;
            plugin.reloadAt.reset();
        }
        else if (known && known->inDevelopment)
        {
            plugin.reloadedAt = known->reloadedAt;
        }
        found.push_back(std::move(plugin));
    }
    for (const Plugin& each : before)
    {
        if (!std::ranges::contains(doubles, each.folder, &Plugin::folder))
        {
            host.withdraw(doubleNotice(each.id));
        }
    }
}

void Plugins::readFolder(const std::vector<std::string>& development)
{
    std::vector<Plugin> found;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(places.folder, error), end; !error && entry != end;
         entry.increment(error))
    {
        std::error_code unknown;
        if (entry->is_directory(unknown) && !pathText(entry->path().filename()).starts_with('.'))
        {
            found.push_back(readPluginIn(entry->path(), pathText(entry->path().filename()), false));
        }
    }
    readDevelopment(found, development);
    std::ranges::sort(found, {}, &Plugin::id);

    std::vector<std::string> toTell; // whose problem is new
    for (const Plugin& plugin : found)
    {
        const Plugin* before = find(plugin.id);
        if (!plugin.problem.empty() && !plugin.isGone && (!before || before->problem != plugin.problem))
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
        now->isStopping = before.isStopping;
        now->round = before.round;
        now->failure = before.failure;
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
        if (!plugin.description || (!plugin.problem.empty() && !plugin.isGone))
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
    if (std::vector<PluginSettings> now = settings(); now != itsSettings)
    {
        itsSettings = std::move(now);
        host.settingsChanged();
    }
    host.watch();
    host.changed();
}

Plugins::Plugin Plugins::readPluginIn(const std::filesystem::path& folder, const std::string& id,
                                      bool inDevelopment) const
{
    Plugin plugin;
    plugin.id = id;
    plugin.folder = folder;
    plugin.inDevelopment = inDevelopment;
    plugin.files = inDevelopment ? filesIn(folder) : "";
    auto off = [&](std::string_view why) {
        plugin.problem = std::format("The plugin \"{}\" stays off: {}.", plugin.id, why);
        return plugin;
    };
    std::vector<std::string> problems;
    std::optional<Json> json;
    if (!isThere(folder / "plugin.json"))
    {
        // An installed one may still be on its way; and it's nothing without this.
        plugin.isGone = inDevelopment;
        plugin.problem = inDevelopment ? "Its folder has no plugin.json" : "";
        return plugin;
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
    for (const Known& entry : consents)
    {
        if (const Plugin* plugin = find(entry.id); plugin && isOn(*plugin))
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
    if (const Command* own = findCommand(command))
    {
        return std::string(own->title);
    }
    auto found = std::ranges::find(itsCommands, command, &PluginCommand::name);
    return found != itsCommands.end() ? found->title : std::string(command);
}

std::string Plugins::shortTitleOf(std::string_view command) const
{
    std::string title = titleOf(command);
    std::string start = nameOf(command.substr(0, command.find('.'))) + ": ";
    return title.starts_with(start) ? title.substr(start.size()) : title;
}

bool Plugins::isOn(const Plugin& plugin) const
{
    return plugin.description && (plugin.problem.empty() || plugin.isGone) && plugin.state != State::Failed &&
           consentTo(plugin.id) == Consent::Allowed;
}

// --- Permission -------------------------------------------------------------------

// The file: [ { "plugin": "hello", "is": "allowed" }, ... ], and for one in
// development, "folder": where it's built.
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
        const Json* folder = entry.find("folder");
        if (plugin && plugin->string() && is && is->string())
        {
            Consent consent = *is->string() == "allowed"   ? Consent::Allowed
                              : *is->string() == "refused" ? Consent::Refused
                              : *is->string() == "crashes" ? Consent::Crashes
                                                           : Consent::Unknown;
            if (consent != Consent::Unknown)
            {
                consents.push_back(
                    {*plugin->string(), consent,
                     folder && folder->string() ? pathFromText(*folder->string()) : std::filesystem::path()});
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
    for (const auto& [id, consent, folder] : consents)
    {
        std::string_view is = consent == Consent::Allowed   ? "allowed"
                              : consent == Consent::Refused ? "refused"
                                                            : "crashes";
        Json::Object entry = {{"plugin", Json(id)}, {"is", Json(is)}};
        if (!folder.empty())
        {
            entry.emplace_back("folder", Json(pathText(folder)));
        }
        list.push_back(Json(std::move(entry)));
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

const Plugins::Known* Plugins::known(std::string_view id) const
{
    auto found = std::ranges::find(consents, id, &Known::id);
    return found != consents.end() ? &*found : nullptr;
}

Plugins::Consent Plugins::consentTo(std::string_view id) const
{
    const Known* entry = known(id);
    return entry ? entry->consent : Consent::Unknown;
}

void Plugins::setConsent(const std::string& id, Consent consent, const std::filesystem::path& folder)
{
    readMemory(); // another Osmium may have been told something
    auto found = std::ranges::find(consents, id, &Known::id);
    if (found != consents.end())
    {
        found->consent = consent; // in its place
        found->folder = folder.empty() ? found->folder : folder;
    }
    else
    {
        consents.push_back({id, consent, folder});
    }
    saveMemory();
    updateCommands();
    host.changed();
}

void Plugins::forgetConsent(const std::string& id)
{
    readMemory();
    std::erase_if(consents, [&](const Known& entry) { return entry.id == id; });
    saveMemory();
    std::erase(askedFor, id);
}

void Plugins::askFor(const Plugin& plugin)
{
    host.notify({
        .about = noticeOf(plugin.id),
        .text = std::format("The plugin \"{}\" is new. Plugins can do anything a program can, such as reading and "
                            "changing your files. Allow only what you trust.",
                            plugin.description->name),
        .buttons = {{"Allow", "", [this, id = plugin.id] { turnOn(id); }},
                    {"Don't Allow", "", [this, id = plugin.id] { turnOff(id); }}},
    });
}

// --- Settings ---------------------------------------------------------------------

std::vector<PluginSettings> Plugins::settings() const
{
    std::vector<PluginSettings> all;
    for (const Plugin& plugin : plugins)
    {
        if (plugin.description)
        {
            all.push_back({plugin.id, plugin.description->settings});
        }
    }
    return all;
}

Json::Object Plugins::valuesOf(const Plugin& plugin) const
{
    Json::Object own;
    for (const PluginSetting& setting :
         plugin.description ? plugin.description->settings : std::vector<PluginSetting>())
    {
        auto value = std::ranges::find(values, setting.name, &Json::Member::first);
        own.emplace_back(setting.name, value != values.end() ? value->second : setting.normal);
    }
    return own;
}

void Plugins::setValues(Json::Object newValues)
{
    std::vector<std::string> before;
    for (const Plugin& plugin : plugins)
    {
        before.push_back(Json(valuesOf(plugin)).write(false));
    }
    values = std::move(newValues);
    for (size_t i = 0; i < plugins.size(); ++i)
    {
        const Plugin& plugin = plugins[i];
        Json::Object own = valuesOf(plugin);
        if (process && (plugin.state == State::Starting || plugin.state == State::Running) &&
            Json(own).write(false) != before[i])
        {
            ask("settings/changed", {{"plugin", Json(plugin.id)}, {"settings", Json(std::move(own))}},
                [this, id = plugin.id, round = plugin.round](const Result<Json>& result) {
                    const Plugin* told = find(id);
                    if (!result && told && told->state == State::Running && told->round == round)
                    {
                        host.notify({.about = "settings " + id,
                                     .text = std::format("The plugin \"{}\" failed to apply its changed settings: {}",
                                                         nameOf(id), result.error().message),
                                     .isError = true});
                    }
                });
        }
    }
    host.changed();
}

// --- The panel --------------------------------------------------------------------

std::vector<PluginInfo> Plugins::list()
{
    std::vector<PluginInfo> all;
    for (const std::vector<Plugin>* some : {&plugins, &doubles})
    {
        for (const Plugin& plugin : *some)
        {
            if (plugin.description || !plugin.problem.empty())
            {
                all.push_back(infoOf(plugin));
            }
        }
    }
    std::ranges::stable_sort(all, {}, &PluginInfo::name);
    return all;
}

PluginInfo Plugins::infoOf(const Plugin& plugin)
{
    using Shown = PluginInfo::State;
    PluginInfo info = {.id = plugin.id,
                       .name = plugin.description ? plugin.description->name : plugin.id,
                       .version = plugin.description ? plugin.description->version : "",
                       .author = plugin.description ? plugin.description->author : "",
                       .description = plugin.description ? plugin.description->description : "",
                       .folder = plugin.folder,
                       .inDevelopment = plugin.inDevelopment,
                       .state = Shown::Error,
                       .mayTurnOff = consentTo(plugin.id) == Consent::Allowed,
                       .problem = plugin.problem,
                       .reloadedAt = plugin.reloadedAt,
                       .settings = {},
                       .buttons = {}};
    if (std::ranges::contains(doubles, plugin.folder, &Plugin::folder))
    {
        return info;
    }
    Json::Object own = valuesOf(plugin); // in the order of the settings
    for (size_t i = 0; i < own.size(); ++i)
    {
        info.settings.emplace_back(plugin.description->settings[i], std::move(own[i].second));
    }

    const PluginInfo::Button offButton = {"Turn Off", "plugins.turnOnOff"};
    const PluginInfo::Button onButton = {"Turn On", "plugins.turnOnOff"};
    const PluginInfo::Button reloadButton = {"Reload", "plugins.reload"};
    if (plugin.isGone)
    {
        return info;
    }
    if (!plugin.problem.empty())
    {
        info.buttons = {reloadButton};
        return info;
    }
    switch (consentTo(plugin.id))
    {
    case Consent::Unknown:
        info.state = Shown::New;
        info.buttons = {{"Allow", "plugins.turnOnOff"}, {"Don't Allow", "", [this, id = plugin.id] { turnOff(id); }}};
        return info;
    case Consent::Refused:
        info.state = Shown::Off;
        info.buttons = {onButton};
        return info;
    case Consent::Crashes:
        info.problem = crashText(info.name, mostRestarts + 1);
        info.buttons = {onButton};
        return info;
    case Consent::Allowed:
        break;
    }
    if (plugin.state == State::Failed)
    {
        info.problem = plugin.failure;
        info.buttons = {{"Restart", restartCommand}, offButton};
        return info;
    }
    if (givenUp && plugin.state == State::Waiting)
    {
        info.problem = givenUp->text;
        for (const Notice::Button& button : givenUp->buttons)
        {
            info.buttons.push_back({button.label, button.command, button.run});
        }
        info.buttons.push_back(offButton);
        return info;
    }
    info.state = plugin.state == State::Off ? Shown::On : Shown::Running;
    info.buttons = {offButton, reloadButton};
    return info;
}

void Plugins::turnOn(const std::string& id)
{
    host.withdraw(noticeOf(id));
    setConsent(id, Consent::Allowed);
}

void Plugins::turnOff(const std::string& id)
{
    host.withdraw(noticeOf(id));
    if (Plugin* plugin = find(id))
    {
        stopPlugin(*plugin);
    }
    setConsent(id, Consent::Refused);
}

// What was running, or was to, is started again at once.
void Plugins::startAnew(Plugin& plugin)
{
    if (plugin.state == State::Off || (givenUp && plugin.state == State::Waiting))
    {
        return;
    }
    if (plugin.state == State::Failed)
    {
        host.withdraw(noticeOf(plugin.id));
    }
    std::vector<std::string> toRun = std::exchange(plugin.toRun, {});
    stopPlugin(plugin);
    if (isOn(plugin))
    {
        plugin.toRun = std::move(toRun);
        need(plugin);
    }
}

void Plugins::reload(const std::string& id)
{
    readFolder({id});
    if (Plugin* plugin = find(id); plugin && plugin->description && plugin->problem.empty())
    {
        plugin->reloadedAt = timeOfDay();
        logInfo("{}: reloaded", id);
        startAnew(*plugin);
        updateCommands(); // it may have failed before
    }
    host.changed();
}

// Its folder has been quiet for a while after a change.
void Plugins::reloadBuilt(const std::string& id)
{
    Plugin& plugin = *find(id);
    plugin.reloadAt.reset();
    bool isBuilt = plugin.description && !plugin.isGone;
    if (!isThere(plugin.folder / "plugin.json"))
    {
        readFolder({id}); // to say so
    }
    else if (filesIn(plugin.folder) == plugin.files)
    {
        if (plugin.isGone)
        {
            readFolder({id});
        }
    }
    else if (!isBuilt || isThere(plugin.folder / pathFromText(plugin.description->assembly)))
    {
        reload(id);
    }
}

void Plugins::addFolder(const std::filesystem::path& folder)
{
    auto wrong = [&](std::string_view why) {
        host.notify({.about = "added folder",
                     .text = std::format("The folder can't be added: {}.", why),
                     .isError = true,
                     .stays = true});
    };
    if (!isThere(folder / "plugin.json"))
    {
        return wrong("it has no plugin.json");
    }
    std::vector<std::string> problems;
    std::optional<Json> json = readUserFile(folder / "plugin.json", problems);
    if (!json)
    {
        return wrong(problems.empty() ? "plugin.json can't be read" : problems.front());
    }
    const Json* id = json->find("id");
    if (!id || !id->string())
    {
        return wrong("its plugin.json has no \"id\"");
    }
    if (std::string why = wrongPluginName(*id->string(), "its \"id\""); !why.empty())
    {
        return wrong(why);
    }
    readMemory();
    const Known* entry = known(*id->string());
    const Plugin* same = find(*id->string());
    if ((entry && !entry->folder.empty()) || (same && (same->description || !same->problem.empty())))
    {
        return wrong(std::format("there's already a plugin called \"{}\"", *id->string()));
    }
    host.withdraw("added folder");
    setConsent(*id->string(), Consent::Allowed, folder);
    readFolder();
}

void Plugins::forget(const std::string& id)
{
    if (Plugin* plugin = find(id); plugin && plugin->inDevelopment)
    {
        host.withdraw(noticeOf(id));
        stopPlugin(*plugin);
        forgetConsent(id);
        std::erase_if(plugins, [&](const Plugin& each) { return each.id == id; });
        readFolder();
    }
}

void Plugins::prepareRemoval(const std::filesystem::path& folder)
{
    auto plugin = std::ranges::find(plugins, folder, &Plugin::folder);
    if (plugin != plugins.end())
    {
        stopPlugin(*plugin);
    }
    host.changed();
}

void Plugins::removed(const std::string& id)
{
    if (const Known* entry = known(id); entry && entry->folder.empty()) // or one in development has the name
    {
        forgetConsent(id);
    }
    readFolder();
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
    host.changed();
    if (plugin.isStopping || givenUp)
    {
        return;
    }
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
    ++plugin.round;
    Json::Array names;
    for (const PluginCommand& command : plugin.description->commands)
    {
        names.push_back(Json(command.name));
    }
    ask("plugin/start",
        {{"plugin", Json(plugin.id)},
         {"assembly", Json(pathText(plugin.description->folder / pathFromText(plugin.description->assembly)))},
         {"commands", Json(std::move(names))},
         {"settings", Json(valuesOf(plugin))}},
        [this, id = plugin.id, round = plugin.round](const Result<Json>& result) {
            Plugin* started = find(id);
            if (!started || started->state != State::Starting || started->round != round)
            {
                return; // it went meanwhile
            }
            std::vector<std::string> toRun = std::exchange(started->toRun, {});
            if (!result)
            {
                started->state = State::Failed;
                started->failure =
                    std::format("The plugin \"{}\" couldn't be started: {}", nameOf(id), result.error().message);
                host.notify({.about = noticeOf(id),
                             .text = started->failure,
                             .isError = true,
                             .buttons = {{"Restart", restartCommand}}});
                updateCommands();
                host.changed();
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
        [this, id = plugin.id, command, round = plugin.round](const Result<Json>& result) {
            Plugin* ran = find(id);
            if (!ran || ran->state != State::Running || ran->round != round)
            {
                return; // it was stopped, so it doesn't matter any more
            }
            if (auto one = std::ranges::find(ran->running, command); one != ran->running.end())
            {
                ran->running.erase(one);
            }
            if (!result)
            {
                host.notify({.about = "command " + command,
                             .text = std::format("\"{}\" of the plugin \"{}\" failed: {}", shortTitleOf(command),
                                                 nameOf(id), result.error().message),
                             .isError = true});
            }
        });
}

// It's no longer there, or no longer to be used, or not in this version.
void Plugins::stopPlugin(Plugin& plugin)
{
    plugin.toRun.clear();
    plugin.running.clear();
    State before = std::exchange(plugin.state, State::Off);
    if (process && (before == State::Starting || before == State::Running))
    {
        plugin.isStopping = true;
        host.withdraw("stuck " + plugin.id);
        ask("plugin/stop", {{"plugin", Json(plugin.id)}}, [this, id = plugin.id](const Result<Json>&) {
            if (Plugin* stopped = find(id))
            {
                stopped->isStopping = false;
                if (stopped->state == State::Waiting)
                {
                    startPlugin(*stopped);
                }
            }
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
    host.changed();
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
        plugin.isStopping = false;
        host.withdraw("stuck " + plugin.id);
    }
    host.changed();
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
    host.changed();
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
        host.notify({.about = noticeOf(guilty),
                     .text = crashText(nameOf(guilty), crashes),
                     .isError = true,
                     .buttons = {{"Turn On", "", [this, guilty] { turnOn(guilty); }}}});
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
    std::vector<std::string> all;
    for (const Plugin& plugin : plugins)
    {
        all.push_back(plugin.id);
    }
    readFolder(all);
    if (std::ranges::contains(plugins, State::Waiting, &Plugin::state))
    {
        startHost();
    }
}

// --- Later ------------------------------------------------------------------------

std::optional<Plugins::Clock::time_point> Plugins::dueAt() const
{
    std::optional<Clock::time_point> due = startAt ? startAt : pinged ? std::optional(*pinged + longestPing) : pingAt;
    for (const Plugin& plugin : plugins)
    {
        due = plugin.reloadAt && (!due || *plugin.reloadAt < *due) ? plugin.reloadAt : due;
    }
    return due;
}

void Plugins::runDue()
{
    Clock::time_point now = host.now();
    std::vector<std::string> quiet;
    for (const Plugin& plugin : plugins)
    {
        if (plugin.reloadAt && *plugin.reloadAt <= now)
        {
            quiet.push_back(plugin.id);
        }
    }
    for (const std::string& id : quiet)
    {
        reloadBuilt(id);
    }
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
