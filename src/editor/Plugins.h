#pragma once

// The plugins there are (spec §9.5): reads what each says about itself, asks
// before one is used for the first time, starts them when they're needed, and
// starts the plugin host again if it crashes. The host itself is a PluginHost.
//
// A plugin is needed when one of its commands is run. It's started then, and
// the host with it, if it's the first.
//
// One in development is used from the folder it's built in, and loaded anew
// after each build.

#include "editor/DotNetAdvice.h"
#include "editor/Notices.h"
#include "editor/PluginDescription.h"
#include "editor/PluginHost.h"
#include "editor/Settings.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace osmium::editor {

// A plugin as the Plugins panel shows it.
struct PluginInfo
{
    enum class State
    {
        New, // the user hasn't said whether to allow it
        Off,
        On,
        Running,
        Error,
    };
    // `command` is one of the panel's or the app's, or empty: then `run` does it.
    struct Button
    {
        std::string label;
        std::string command;
        std::function<void()> run = {};
    };
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::filesystem::path folder; // no two have the same
    bool inDevelopment = false;
    State state = State::Off;
    bool mayTurnOff = false;                              // else it may be turned on
    std::string problem;                                  // for State::Error
    std::string reloadedAt;                               // "14:03", or empty
    std::vector<std::pair<PluginSetting, Json>> settings; // with their values
    std::vector<Button> buttons;                          // without those that all have
};

class Plugins
{
public:
    using Clock = std::chrono::steady_clock;

    struct Host
    {
        // Runs something on the main thread, soon. From any thread.
        std::function<void(std::function<void()>)> toMainThread;
        std::function<Clock::time_point()> now;
        std::function<void(Notice)> notify;
        std::function<void(const std::string& about)> withdraw; // a notice that no longer holds
        // commands() are others.
        std::function<void()> commandsChanged;
        std::function<void()> settingsChanged;             // settings() are: setValues() is to follow
        std::function<void()> changed;                     // something in list() is
        std::function<void()> watch;                       // foldersToWatch() may be others
        std::function<void(const std::string& text)> copy; // to the clipboard
        std::function<void(const std::string& page)> openPage;
    };
    struct Places // any may be empty, if there's none
    {
        std::filesystem::path program; // the plugin host
        std::filesystem::path folder;  // has a folder for each plugin
        std::filesystem::path memory;  // the file that says what was allowed
    };

    Plugins(Host host, Places places, DotNetAdvice advice);
    ~Plugins(); // gives plugins a moment to stop
    Plugins(const Plugins&) = delete;
    Plugins& operator=(const Plugins&) = delete;

    // Reads what there is, and makes the folder if it isn't there.
    void load();
    std::vector<std::filesystem::path> foldersToWatch() const;
    void foldersChanged(std::span<const std::filesystem::path> folders);

    // Of the plugins that are on, those that were allowed first come first.
    // Titles are for the palette: "Hello: Say Hello".
    const std::vector<PluginCommand>& commands() const
    {
        return itsCommands;
    }
    void run(std::string_view command); // nothing if it isn't one of them
    // Of any command: "Hello: Say Hello". The short one is without the name.
    std::string titleOf(std::string_view command) const;
    std::string shortTitleOf(std::string_view command) const;

    // Which settings there are, also of plugins that are off.
    std::vector<PluginSettings> settings() const;
    // What they're set to now, by name. Tells the plugins what's new.
    void setValues(Json::Object newValues);

    // --- For the panel ---
    std::vector<PluginInfo> list();     // by name
    void turnOn(const std::string& id); // which allows it, if it's new
    void turnOff(const std::string& id);
    void reload(const std::string& id);
    // One in development, by the folder it's built in. That allows it.
    void addFolder(const std::filesystem::path& folder);
    // Takes one in development off the list.
    void forget(const std::string& id);
    // For an installed one whose folder is to be deleted: ends it. After that,
    // it's forgotten what the user said about it.
    void prepareRemoval(const std::filesystem::path& folder);
    void removed(const std::string& id);

    // Ends the host and starts again, also what was given up.
    void restart();

    // When to call runDue(): the host is to be started again, or to be asked
    // whether it still answers. Nothing if there's neither.
    std::optional<Clock::time_point> dueAt() const;
    void runDue();

private:
    enum class Consent
    {
        Unknown, // it's new
        Allowed,
        Refused,
        Crashes, // allowed, but it kept crashing
    };
    struct Known // a plugin that the user has said something about
    {
        std::string id;
        Consent consent;
        std::filesystem::path folder; // of one in development
    };
    enum class State
    {
        Off,     // hasn't been needed
        Waiting, // for the host
        Starting,
        Running,
        Failed, // couldn't be started
    };
    struct Plugin
    {
        std::string id;
        std::optional<PluginDescription> description; // nothing if there's a mistake in it
        std::string problem;                          // which; or why it can't be used otherwise
        std::filesystem::path folder;
        bool inDevelopment = false;
        bool isGone = false;                       // in development, and there's nothing in its folder now
        std::string files;                         // what they were like when it was read: another text after a build
        std::optional<Clock::time_point> reloadAt; // unless its folder changes again before
        std::string reloadedAt;                    // a time of day
        State state = State::Off;
        bool isStopping = false;          // it hasn't answered yet; if it's Waiting, it's started then
        uint64_t round = 0;               // how often it was started: answers of an earlier round are late
        std::string failure;              // for State::Failed
        std::vector<std::string> toRun;   // commands, once it's running
        std::vector<std::string> running; // the same, that haven't ended
    };

    // Of those in development, only these are read again.
    void readFolder(const std::vector<std::string>& development = {});
    Plugin readPluginIn(const std::filesystem::path& folder, const std::string& id, bool inDevelopment) const;
    void readDevelopment(std::vector<Plugin>& found, const std::vector<std::string>& again);
    void reloadBuilt(const std::string& id);
    void startAnew(Plugin& plugin);
    void readMemory();
    void saveMemory() const;
    const Known* known(std::string_view id) const;
    Consent consentTo(std::string_view id) const;
    void setConsent(const std::string& id, Consent consent, const std::filesystem::path& folder = {});
    void forgetConsent(const std::string& id);
    void askFor(const Plugin& plugin);
    bool isOn(const Plugin& plugin) const;
    void updateCommands();
    Json::Object valuesOf(const Plugin& plugin) const;
    PluginInfo infoOf(const Plugin& plugin);

    Plugin* find(std::string_view id);
    std::string nameOf(std::string_view id) const; // for people
    void need(Plugin& plugin);
    void startHost();
    void startPlugin(Plugin& plugin);
    void runCommand(Plugin& plugin, const std::string& command);
    void stopPlugin(Plugin& plugin);
    void stopHost();
    void hostEnded(PluginHost::End end, const std::string& reason);
    void crashed(const std::string& reason);
    void giveUp(Notice notice);
    bool isWaitingForAnswer() const;
    template <class Then>
    void ask(std::string_view method, Json::Object parameters, Then then);

    Host host;
    Places places;
    DotNetAdvice advice;
    std::vector<Plugin> plugins; // by id
    std::vector<Plugin> doubles; // installed, but one in development has the name
    std::vector<Known> consents; // the first given comes first
    std::vector<PluginSettings> itsSettings;
    Json::Object values;               // of the settings
    std::vector<std::string> askedFor; // since the start
    std::vector<PluginCommand> itsCommands;

    std::unique_ptr<PluginHost> process;
    std::vector<std::unique_ptr<PluginHost>> leaving; // were told to stop
    std::string culprit;                              // the plugin that the host says it crashes because of
    int crashes = 0;                                  // since it last ran well
    Clock::time_point lastCrash;
    std::optional<Clock::time_point> startAt; // after a crash
    std::optional<Notice> givenUp;            // why it isn't started any more

    size_t unanswered = 0;                   // requests, without pings
    std::optional<Clock::time_point> pingAt; // the next
    std::optional<Clock::time_point> pinged; // the one that has no answer yet
    std::shared_ptr<bool> alive;             // for what's on its way to the main thread
};

} // namespace osmium::editor
