#pragma once

// The plugins there are (spec §9.5): reads what each says about itself, asks
// before one is used for the first time, starts them when they're needed, and
// starts the plugin host again if it crashes. The host itself is a PluginHost.
//
// A plugin is needed when one of its commands is run. It's started then, and
// the host with it, if it's the first.

#include "editor/DotNetAdvice.h"
#include "editor/Notices.h"
#include "editor/PluginDescription.h"
#include "editor/PluginHost.h"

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
        State state = State::Off;
        std::vector<std::string> toRun;   // commands, once it's running
        std::vector<std::string> running; // the same, that haven't ended
    };

    void readFolder();
    Plugin readPluginIn(const std::filesystem::path& folder) const;
    void readMemory();
    void saveMemory() const;
    Consent consentTo(std::string_view id) const;
    void setConsent(const std::string& id, Consent consent);
    void askFor(const Plugin& plugin);
    bool isOn(const Plugin& plugin) const;
    void updateCommands();

    Plugin* find(std::string_view id);
    std::string nameOf(std::string_view id) const; // for people
    std::string titleOf(std::string_view command) const;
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
    std::vector<Plugin> plugins;                           // by id
    std::vector<std::pair<std::string, Consent>> consents; // the first given comes first
    std::vector<std::string> askedFor;                     // since the start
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
