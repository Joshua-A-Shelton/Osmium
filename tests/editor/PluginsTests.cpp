// The plugins there are, with the real plugin host and the plugin in
// tests/plugins/hello, which does what its commands say.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "editor/Commands.h"
#include "editor/DotNetAdvice.h"
#include "editor/Plugins.h"
#include "editor/UserFiles.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

using namespace osmium;
using namespace osmium::editor;
using namespace std::chrono_literals;

namespace {

std::optional<PluginDescription> read(const std::string& text, std::string& problem, std::vector<std::string>& unknown)
{
    Result<Json> json = Json::parse(text);
    REQUIRE(json);
    return readPlugin(*json, "hello", problem, unknown);
}

std::string problemIn(const std::string& text)
{
    std::string problem;
    std::vector<std::string> unknown;
    CHECK(!read(text, problem, unknown));
    return problem;
}

struct PluginsFixture
{
    std::filesystem::path top = std::filesystem::temp_directory_path() / "osmium-plugins-test";
    std::mutex mutex;
    std::condition_variable posted;
    std::deque<std::function<void()>> tasks;
    Plugins::Clock::time_point now{1000h};
    std::vector<Notice> notices;
    std::vector<std::string> withdrawn;
    int changes = 0;
    int settingsChanges = 0;
    std::string copied;
    std::string program = OSMIUM_PLUGIN_HOST;
    std::unique_ptr<Plugins> plugins;

    PluginsFixture()
    {
        std::filesystem::remove_all(top);
        start();
    }
    ~PluginsFixture()
    {
        plugins.reset();
        std::filesystem::remove_all(top);
    }
    void start()
    {
        plugins.reset();
        plugins = std::make_unique<Plugins>(
            Plugins::Host{
                .toMainThread =
                    [this](std::function<void()> task) {
                        std::lock_guard lock(mutex);
                        tasks.push_back(std::move(task));
                        posted.notify_all();
                    },
                .now = [this] { return now; },
                .notify = [this](Notice notice) { notices.push_back(std::move(notice)); },
                .withdraw = [this](const std::string& about) { withdrawn.push_back(about); },
                .commandsChanged = [this] { ++changes; },
                .settingsChanged = [this] { ++settingsChanges; },
                .changed = [] {},
                .watch = [] {},
                .copy = [this](const std::string& text) { copied = text; },
                .openPage = [](const std::string&) {},
            },
            Plugins::Places{pathFromText(program), top / "plugins", top / "state" / "plugins.json"},
            adviceForLinux("ID=arch\n"));
        plugins->load();
    }
    void write(const std::string& id, const std::string& json)
    {
        std::filesystem::create_directories(top / "plugins" / id);
        std::ofstream(top / "plugins" / id / "plugin.json") << json;
        changed();
    }
    void changed()
    {
        std::vector<std::filesystem::path> folders = plugins->foldersToWatch();
        plugins->foldersChanged(folders);
    }
    void addHello()
    {
        std::filesystem::create_directories(top / "plugins");
        std::filesystem::copy(OSMIUM_HELLO_PLUGIN, top / "plugins" / "hello");
        changed();
    }
    // The build folder of a plugin in development.
    std::filesystem::path development()
    {
        std::filesystem::path folder = top / "project" / "debug";
        std::filesystem::create_directories(folder.parent_path());
        std::filesystem::copy(OSMIUM_HELLO_PLUGIN, folder);
        return folder;
    }
    // Says that the folder changed, and lets half a second go by.
    void built(const std::filesystem::path& folder)
    {
        plugins->foldersChanged(std::vector{folder});
        now += 500ms;
        plugins->runDue();
    }
    // Of the only plugin there is.
    PluginInfo info()
    {
        std::vector<PluginInfo> list = plugins->list();
        REQUIRE(list.size() == 1);
        return list[0];
    }
    std::string buttons()
    {
        std::string labels;
        for (const PluginInfo::Button& button : info().buttons)
        {
            labels += button.label + ";";
        }
        return labels;
    }
    // Presses the button on the last notice that has it.
    void press(const std::string& label)
    {
        for (size_t i = notices.size(); i-- > 0;)
        {
            for (const Notice::Button& button : notices[i].buttons)
            {
                if (button.label == label)
                {
                    auto run = button.run;
                    run ? run() : plugins->restart();
                    return;
                }
            }
        }
        FAIL("no such button: " << label);
    }
    bool hasNotice(const std::string& text) const
    {
        return std::ranges::contains(notices, text, &Notice::text);
    }
    // Runs what's posted, as the main loop does, until the condition holds.
    template <class Condition>
    bool wait(Condition condition)
    {
        auto end = std::chrono::steady_clock::now() + 30s;
        while (!condition())
        {
            std::unique_lock lock(mutex);
            if (!posted.wait_until(lock, end, [this] { return !tasks.empty(); }))
            {
                return false;
            }
            std::function<void()> task = std::move(tasks.front());
            tasks.pop_front();
            lock.unlock();
            task();
        }
        return true;
    }
    bool waitForNotice(const std::string& text)
    {
        bool came = wait([&] { return hasNotice(text); });
        if (!came)
        {
            for (const Notice& notice : notices)
            {
                MESSAGE("there was: " << notice.text);
            }
        }
        return came;
    }
};

} // namespace

TEST_CASE("plugin.json: everything in it")
{
    std::string problem;
    std::vector<std::string> unknown;
    std::optional<PluginDescription> plugin = read(R"({
        "name": "Hello", "version": "0.1", "author": "A", "description": "D", "api": 1, "assembly": "Hello.dll",
        "commands": {
            "hello.greet": { "title": "Say Hello", "keys": "Ctrl+Alt+H", "context": "editor", "icon": "x" },
            "hello.more": { "title": "More" }, // a comment
        },
        "colour": "red" })",
                                                   problem, unknown);
    REQUIRE(plugin);
    CHECK(plugin->name == "Hello");
    CHECK(plugin->version == "0.1");
    CHECK(plugin->author == "A");
    CHECK(plugin->description == "D");
    CHECK(plugin->assembly == "Hello.dll");
    REQUIRE(plugin->commands.size() == 2);
    CHECK(plugin->commands[0].title == "Say Hello");
    CHECK(ui::keysText(plugin->commands[0].keys) == "Ctrl+Alt+H");
    CHECK(plugin->commands[0].context == "editor");
    CHECK(plugin->commands[1].keys.empty());
    CHECK(unknown == std::vector<std::string>{"colour", "hello.greet: icon"});
}

TEST_CASE("plugin.json: mistakes, with their lines")
{
    CHECK(problemIn("[]") == "line 1: expected a plugin's description, in { }");
    CHECK(problemIn("{\n}") == "line 1: \"name\" is missing, or isn't text");
    CHECK(problemIn("{ \"name\": \"H\",\n\"api\": \"1\" }") ==
          "line 2: \"api\" is missing, or isn't a whole number from 1");
    CHECK(problemIn("{ \"name\": \"H\", \"api\": 1 }") == "line 1: \"assembly\" is missing");
    CHECK(problemIn("{ \"name\": \"H\", \"api\": 1, \"assembly\": \"../x.dll\" }") ==
          "line 1: \"assembly\" isn't the name of a file in the plugin's folder");
    auto command = [](const std::string& text) {
        return problemIn("{ \"name\": \"H\", \"api\": 1, \"assembly\": \"a\", \"commands\": {\n" + text + "} }");
    };
    CHECK(command("\"file.save\": { \"title\": \"T\" }") ==
          "line 2: \"file.save\" isn't a name for a command of this plugin, such as \"hello.run\"");
    CHECK(command("\"hello.a\": { }") == "line 2: \"hello.a\" has no \"title\"");
    CHECK(command("\"hello.a\": { \"title\": \"T\", \"keys\": \"Ctrl+\" }") == "line 2: \"Ctrl+\" isn't a shortcut");
    CHECK(command("\"hello.a\": { \"title\": \"T\", \"context\": \"moon\" }") == "line 2: unknown context \"moon\"");
}

TEST_CASE("plugins: names their folders can have")
{
    CHECK(wrongPluginName("hello").empty());
    CHECK(wrongPluginName("Word-Count2").empty());
    for (const char* wrong : {"", "a b", "a.b", "a_b", "ä", "file", "Edit", "plugins"})
    {
        CAPTURE(wrong);
        CHECK(!wrongPluginName(wrong).empty());
    }
}

TEST_CASE("plugins: how to get .NET")
{
    CHECK(adviceForLinux("NAME=\"Arch Linux\"\nID=arch\n").command == "sudo pacman -S dotnet-runtime");
    CHECK(adviceForLinux("ID=linuxmint\nID_LIKE=\"ubuntu debian\"\n").command ==
          "sudo apt install dotnet-runtime-10.0");
    CHECK(adviceForLinux("ID=\"rocky\"\nID_LIKE=\"rhel centos fedora\"").command ==
          "sudo dnf install dotnet-runtime-10.0");
    DotNetAdvice debian = adviceForLinux("ID=debian\n");
    CHECK(debian.command.empty());
    CHECK(debian.pageLabel == "Installation Guide");
    CHECK(noDotNetText("A", debian) == "The plugin \"A\" needs .NET 10 or newer, which wasn't found. Install it, then "
                                       "choose Restart.");
    CHECK(noDotNetText("A", adviceForLinux("")) ==
          "The plugin \"A\" needs .NET 10 or newer, which wasn't found. Install it with your package manager, then "
          "choose Restart.");
}

TEST_CASE("plugins: a new one is asked about, and what was said is kept")
{
    PluginsFixture f;
    CHECK(std::filesystem::is_directory(f.top / "plugins"));
    CHECK(f.notices.empty());
    f.write("one", R"({ "name": "One", "api": 1, "assembly": "One.dll", "commands": { "one.a": { "title": "A" } } })");
    REQUIRE(f.notices.size() == 1);
    CHECK(f.notices[0].text == "The plugin \"One\" is new. Plugins can do anything a program can, such as reading and "
                               "changing your files. Allow only what you trust.");
    f.changed(); // only once
    CHECK(f.notices.size() == 1);
    CHECK(f.plugins->commands().empty());
    f.start(); // but again at the next start
    CHECK(f.notices.size() == 2);

    f.press("Allow");
    REQUIRE(f.plugins->commands().size() == 1);
    CHECK(f.plugins->commands()[0].title == "One: A");
    CHECK(f.changes == 1);
    f.start();
    CHECK(f.notices.size() == 2);
    CHECK(f.plugins->commands().size() == 1);

    f.write("two", R"({ "name": "Two", "api": 1, "assembly": "Two.dll", "commands": { "two.a": { "title": "A" } } })");
    f.press("Don't Allow");
    f.start();
    CHECK(f.notices.size() == 3);
    CHECK(f.plugins->commands().size() == 1);

    std::filesystem::remove_all(f.top / "plugins" / "one");
    f.changed();
    CHECK(f.plugins->commands().empty());
}

TEST_CASE("plugins: mistakes are told once, and gone when corrected")
{
    PluginsFixture f;
    f.write("one", "{\n \"name\": 5 }");
    REQUIRE(f.notices.size() == 1);
    CHECK(f.notices[0].text ==
          "The plugin \"one\" stays off: plugin.json, line 2: \"name\" is missing, or isn't text.");
    f.changed();
    CHECK(f.notices.size() == 1);
    f.write("one", "{");
    CHECK(f.notices.size() == 2);
    f.write("one", R"({ "name": "One", "api": 99 })");
    CHECK(f.notices.back().text == "The plugin \"One\" was made for a newer version of Osmium, so it isn't started.");
    f.write("one", R"({ "name": "One", "api": 1, "assembly": "One.dll" })");
    CHECK(f.withdrawn.back() == "plugin one");
    CHECK(f.notices.back().buttons.size() == 2); // asked, now that it can be used
    f.write("file", R"({ "name": "F", "api": 1, "assembly": "F.dll" })");
    CHECK(f.notices.back().text ==
          "The plugin \"file\" stays off: Osmium's own commands begin with its folder's name.");
    size_t before = f.notices.size();
    std::filesystem::create_directories(f.top / "plugins" / "empty"); // may be on its way
    f.changed();
    CHECK(f.notices.size() == before);
}

#if defined(OSMIUM_HELLO_PLUGIN)

TEST_CASE("plugins: runs a command")
{
    PluginsFixture f;
    f.addHello();
    f.press("Allow");
    CHECK(!f.plugins->dueAt());
    f.plugins->run("hello.nothing"); // isn't one
    CHECK(!f.plugins->dueAt());
    f.plugins->run("hello.greet");
    f.plugins->run("hello.greet"); // before it's there
    CHECK(f.waitForNotice("Hello: Hello!"));
    CHECK(f.waitForNotice("Hello: Hello again! (2)"));
    f.plugins->run("hello.fail");
    CHECK(f.waitForNotice("\"Fail\" of the plugin \"Hello\" failed: this always fails"));
    CHECK(f.wait([&] { return !f.plugins->dueAt(); })); // nothing's asked, so there's nothing to watch over
    f.plugins->restart();
    f.plugins->run("hello.greet");
    size_t before = f.notices.size();
    CHECK(f.wait([&] { return f.notices.size() > before; }));
    CHECK(f.notices.back().text == "Hello: Hello!"); // it began anew

    f.withdrawn.clear();
    f.plugins.reset();
    CHECK(f.withdrawn.empty()); // there may be nothing left to show it
}

TEST_CASE("plugins: one that can't be started")
{
    PluginsFixture f;
    f.addHello();
    f.press("Allow");
    std::filesystem::rename(f.top / "plugins" / "hello" / "Hello.dll", f.top / "Hello.dll");
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("The plugin \"Hello\" couldn't be started: Hello.dll wasn't found."));
    CHECK(f.plugins->commands().empty());
    std::filesystem::rename(f.top / "Hello.dll", f.top / "plugins" / "hello" / "Hello.dll");
    f.press("Restart");
    REQUIRE(!f.plugins->commands().empty());
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello!"));
}

TEST_CASE("plugins: crashes")
{
    PluginsFixture f;
    f.addHello();
    f.press("Allow");
    for (int seconds : {1, 2, 4})
    {
        f.notices.clear();
        f.plugins->run("hello.crash");
        CHECK(f.waitForNotice("\"Hello: Crash\" was interrupted, as plugins have crashed. They are being restarted."));
        REQUIRE(f.plugins->dueAt());
        CHECK(*f.plugins->dueAt() == f.now + std::chrono::seconds(seconds));
        f.now += std::chrono::seconds(seconds);
        f.plugins->runDue();
    }
    f.plugins->run("hello.crash");
    CHECK(f.waitForNotice("The plugin \"Hello\" has crashed 4 times, so it's turned off. The log says more."));
    CHECK(f.plugins->commands().empty());
    CHECK(!f.plugins->dueAt());

    f.notices.clear();
    f.start(); // it stays off, and isn't asked about
    CHECK(f.notices.empty());
    CHECK(f.plugins->commands().empty());
}

TEST_CASE("plugins: turned on again after crashing")
{
    PluginsFixture f;
    f.addHello();
    f.press("Allow");
    for (int i = 0; i < 4; ++i)
    {
        f.notices.clear();
        f.plugins->run("hello.crash");
        REQUIRE(f.wait([&] { return !f.notices.empty(); }));
        f.now += 5s;
        f.plugins->runDue();
    }
    f.press("Turn On");
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello!"));
}

TEST_CASE("plugins: a host that doesn't answer has crashed")
{
    PluginsFixture f;
    f.program = OSMIUM_TEST_PROGRAM; // never answers, without an argument
    f.start();
    f.addHello();
    f.press("Allow");
    f.plugins->run("hello.greet");
    REQUIRE(f.plugins->dueAt() == f.now + 5s);
    f.now += 5s;
    f.plugins->runDue(); // asks whether it's there
    REQUIRE(f.plugins->dueAt() == f.now + 10s);
    f.now += 1h; // the computer slept
    f.plugins->runDue();
    REQUIRE(f.plugins->dueAt() == f.now + 10s);
    f.now += 10s;
    f.plugins->runDue();
    CHECK(f.plugins->dueAt() == f.now + 1s); // it's started again
}

TEST_CASE("plugins: what the panel shows of one")
{
    using Shown = PluginInfo::State;
    PluginsFixture f;
    f.addHello();
    CHECK(f.info().state == Shown::New);
    CHECK(f.buttons() == "Allow;Don't Allow;");
    CHECK(f.info().settings.size() == 3);
    CHECK(*f.info().settings[0].second.string() == "Hello!");
    f.info().buttons[1].run();
    CHECK(f.info().state == Shown::Off);
    CHECK(f.buttons() == "Turn On;");
    f.plugins->turnOn("hello");
    CHECK(f.info().state == Shown::On);
    CHECK(f.buttons() == "Turn Off;Reload;");
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello!"));
    CHECK(f.info().state == Shown::Running);

    // Turned off while it's at something: that's ended, and not talked about.
    f.plugins->run("hello.wait");
    size_t before = f.notices.size();
    f.plugins->turnOff("hello");
    CHECK(f.info().state == Shown::Off);
    CHECK(f.plugins->commands().empty());
    CHECK(f.wait([&] { return !f.plugins->dueAt(); }));
    CHECK(f.notices.size() == before);

    f.plugins->turnOn("hello");
    f.plugins->run("hello.greet");
    CHECK(f.wait([&] { return f.notices.size() > before; }));
    CHECK(f.notices.back().text == "Hello: Hello!");

    f.plugins->turnOff("hello");
    std::filesystem::remove(f.top / "plugins" / "hello" / "Hello.dll");
    f.plugins->turnOn("hello");
    f.plugins->run("hello.greet");
    std::string failed = "The plugin \"Hello\" couldn't be started: Hello.dll wasn't found.";
    CHECK(f.waitForNotice(failed));
    CHECK(f.info().state == Shown::Error);
    CHECK(f.info().problem == failed);
    CHECK(f.buttons() == "Restart;Turn Off;");

    f.write("hello", "{ }");
    CHECK(f.info().state == Shown::Error);
    CHECK(f.buttons() == "Reload;");
}

TEST_CASE("plugins: settings reach the plugin")
{
    PluginsFixture f;
    f.addHello();
    CHECK(f.settingsChanges > 0);
    f.press("Allow");
    f.plugins->setValues({{"hello.greeting", Json("Good day")}, {"other.x", Json(1.0)}});
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Good day"));
    f.plugins->reload("hello"); // while it runs
    CHECK(f.info().state == PluginInfo::State::Running);
    f.plugins->setValues({{"hello.greeting", Json("Good night")}});
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Good night"));
    f.plugins->setValues({{"hello.greeting", Json("")}});
    CHECK(f.waitForNotice("The plugin \"Hello\" failed to apply its changed settings: there's nothing to say"));
    CHECK(f.info().reloadedAt.size() == 5);
}

TEST_CASE("plugins: one in development")
{
    using Shown = PluginInfo::State;
    PluginsFixture f;
    std::filesystem::path folder = f.development();
    f.plugins->addFolder(f.top);
    CHECK(f.notices.back().text == "The folder can't be added: it has no plugin.json.");
    f.plugins->addFolder(folder);
    CHECK(f.notices.size() == 1); // adding it is allowing it
    CHECK(f.info().state == Shown::On);
    CHECK(f.info().inDevelopment);
    f.plugins->addFolder(folder);
    CHECK(f.notices.back().text == "The folder can't be added: there's already a plugin called \"hello\".");
    f.start(); // it's remembered
    CHECK(f.info().state == Shown::On);
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello!"));

    // Nothing in it is different.
    f.built(folder);
    CHECK(f.info().reloadedAt.empty());
    // A build: it's running again at once, and begins anew.
    std::ofstream(folder / "Hello.deps.json", std::ios::app) << "\n";
    f.plugins->foldersChanged(std::vector{folder});
    CHECK(f.plugins->dueAt() == f.now + 500ms);
    f.now += 300ms;
    f.plugins->foldersChanged(std::vector{folder}); // still being built
    f.now += 300ms;
    f.plugins->runDue();
    CHECK(f.info().reloadedAt.empty());
    f.now += 200ms;
    f.plugins->runDue();
    CHECK(!f.info().reloadedAt.empty());
    CHECK(f.info().state == Shown::Running);
    f.notices.clear();
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello!"));

    // Cleaned: it runs on, and comes back.
    std::filesystem::rename(folder, f.top / "elsewhere");
    CHECK(std::ranges::contains(f.plugins->foldersToWatch(), folder.parent_path()));
    f.built(folder);
    CHECK(f.info().state == Shown::Error);
    CHECK(f.info().problem == "Its folder has no plugin.json");
    CHECK(f.buttons() == "");
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello again! (2)"));
    size_t before = f.notices.size();
    std::filesystem::rename(f.top / "elsewhere", folder);
    f.built(folder.parent_path());
    CHECK(f.info().state == Shown::Running);
    CHECK(f.notices.size() == before);

    // One of the same name is installed.
    f.addHello();
    CHECK(f.notices.back().text == "The plugin \"Hello\" stays off: one in development has the same name.");
    REQUIRE(f.plugins->list().size() == 2);
    CHECK(std::ranges::count(f.plugins->list(), Shown::Error, &PluginInfo::state) == 1);
    f.changed();
    CHECK(f.notices.size() == before + 1);
    f.plugins->removed("hello"); // says nothing about the one in development
    f.plugins->forget("hello");
    CHECK(std::filesystem::exists(folder / "plugin.json"));
    CHECK(!f.info().inDevelopment);
    CHECK(f.info().state == Shown::New);
    f.plugins->addFolder(folder);
    CHECK(f.notices.back().text == "The folder can't be added: there's already a plugin called \"hello\".");
    f.press("Allow");
    f.plugins->prepareRemoval(f.top / "plugins" / "hello");
    std::filesystem::remove_all(f.top / "plugins" / "hello");
    f.changed(); // the watcher may be first
    f.plugins->removed("hello");
    CHECK(f.plugins->list().empty());
    f.addHello();
    CHECK(f.info().state == Shown::New); // asked about again
}

TEST_CASE("plugins: a reload doesn't wait long for one that hangs")
{
    PluginsFixture f;
    f.addHello();
    f.press("Allow");
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello!"));
    f.plugins->run("hello.hang");
    auto began = std::chrono::steady_clock::now();
    f.plugins->reload("hello");
    f.notices.clear();
    f.plugins->run("hello.greet");
    CHECK(f.waitForNotice("Hello: Hello!"));
    CHECK(std::chrono::steady_clock::now() - began < 8s);
}

#endif

TEST_CASE("plugins: without a host")
{
    PluginsFixture f;
    f.program = "osmium-no-such-program";
    f.start();
    f.write("one", R"({ "name": "One", "api": 1, "assembly": "One.dll", "commands": { "one.a": { "title": "A" } } })");
    f.press("Allow");
    f.plugins->run("one.a");
    size_t count = f.notices.size();
    CHECK(f.notices.back().buttons.back().label == "Restart");
    f.plugins->run("one.a"); // says it again
    CHECK(f.notices.size() == count + 1);
}

TEST_CASE("plugins: their keys, and the user's")
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-plugin-keys-test";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "keys.json") << R"([ { "keys": "Ctrl+Alt+1", "command": "one.mine" },
        { "keys": "Ctrl+Alt+2", "command": null },
        { "keys": "Ctrl+Alt+3", "command": "gone.away" },
        { "keys": "Ctrl+Alt+4", "command": "file.sav" } ])";
    UserFiles files(folder);
    auto command = [](const char* name, const char* keys) {
        return PluginCommand{.name = name, .title = "T", .keys = *ui::parseKeys(keys), .context = ""};
    };
    std::vector<std::string> problems = files.setPluginCommands({
        command("one.a", "Ctrl+Alt+5"),
        command("two.a", "Ctrl+Alt+5"), // the first has it
        command("one.b", "Ctrl+S"),     // so has Osmium
        command("one.c", "Ctrl+Alt+1"), // the user has another for it
        command("one.d", "Ctrl+Alt+2"), // or none
        command("one.mine", "Ctrl+Alt+6"),
    });
    CHECK(problems == std::vector<std::string>{"keys.json, line 4: unknown command \"file.sav\""});
    auto runs = [&](const char* keys) {
        const ui::KeyBinding* found = files.keymap().find(*ui::parseKeys(keys), {});
        return found ? found->command : "";
    };
    CHECK(runs("Ctrl+Alt+5") == "one.a");
    CHECK(runs("Ctrl+S") == "file.save");
    CHECK(runs("Ctrl+Alt+1") == "one.mine");
    CHECK(runs("Ctrl+Alt+2") == "");
    CHECK(runs("Ctrl+Alt+6") == "one.mine");
    std::filesystem::remove_all(folder);
}

TEST_CASE("plugins: keys they didn't get")
{
    UserFiles files{std::filesystem::path()};
    auto command = [](const char* name, const char* keys) {
        return PluginCommand{.name = name, .title = "T", .keys = *ui::parseKeys(keys), .context = ""};
    };
    files.setPluginCommands(
        {command("one.a", "Ctrl+Alt+5"), command("two.a", "Ctrl+Alt+5"), command("one.b", "Ctrl+S")});
    REQUIRE(files.lostKeys().size() == 2);
    CHECK(files.lostKeys()[0].command == "two.a");
    CHECK(files.lostKeys()[0].takenBy == "one.a");
    CHECK(files.lostKeys()[1].takenBy == "file.save");
}

TEST_CASE("plugins: keys the user gives and takes")
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-plugin-lost-test";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "keys.json") << R"([ { "keys": "Ctrl+Alt+1", "command": "one.a" },
        { "keys": "Ctrl+Alt+2", "command": "file.save" },
        { "keys": "Ctrl+Alt+3", "command": null },
        { "keys": "Ctrl+Alt+5", "command": "one.d" } ])";
    UserFiles files(folder);
    auto command = [](const char* name, const char* keys) {
        return PluginCommand{.name = name, .title = "T", .keys = *ui::parseKeys(keys), .context = ""};
    };
    files.setPluginCommands({
        command("one.a", "Ctrl+S"),       // Osmium's, but it has others
        command("one.b", "Ctrl+Alt+2 A"), // the first of them is the user's
        command("one.c", "Ctrl+Alt+3"),   // no one's
        command("one.d", "Ctrl+Alt+4"),   // it has both
    });
    REQUIRE(files.lostKeys().size() == 2);
    CHECK(files.lostKeys()[0].command == "one.a");
    CHECK(files.lostKeys()[0].hasOther);
    CHECK(files.lostKeys()[1].command == "one.b");
    CHECK(files.lostKeys()[1].takenBy == "file.save");
    CHECK(!files.lostKeys()[1].hasOther);
    std::filesystem::remove_all(folder);
}

TEST_CASE("plugin.json: settings")
{
    auto withSetting = [](const std::string& setting) {
        return R"({ "name": "H", "api": 1, "assembly": "H.dll", "settings": { )" + setting + " } }";
    };
    std::string problem;
    std::vector<std::string> unknown;
    auto read1 = [&](const std::string& setting) {
        std::optional<PluginDescription> plugin = read(withSetting(setting), problem, unknown);
        REQUIRE_MESSAGE(plugin, problem);
        return plugin->settings[0];
    };
    auto takes = [](const PluginSetting& setting, const std::string& value) {
        return setting.takes(*Json::parse(value));
    };
    PluginSetting number = read1(R"("hello.n": { "default": 5, "minimum": 1, "maximum": 10.5 })");
    CHECK(takes(number, "10.5"));
    CHECK(!takes(number, "11"));
    CHECK(!takes(number, "\"5\""));
    CHECK(number.expected() == "a number from 1 to 10.5");
    PluginSetting choice = read1(R"("hello.c": { "default": "a", "choices": ["a", "b", "c"], "projects": true })");
    CHECK(takes(choice, "\"b\""));
    CHECK(!takes(choice, "\"d\""));
    CHECK(choice.expected() == "\"a\", \"b\" or \"c\"");
    CHECK(choice.forProjects);
    PluginSetting list = read1(R"("hello.l": { "default": [], "wide": true })");
    CHECK(takes(list, "[\"x\"]"));
    CHECK(!takes(list, "[1]"));
    CHECK(unknown == std::vector<std::string>{"hello.l: wide"});

    CHECK(problemIn(withSetting(R"("other.n": { "default": 5 })")) ==
          "line 1: \"other.n\" isn't a name for a setting of this plugin, such as \"hello.size\"");
    CHECK(problemIn(withSetting(R"("hello.n": { "default": null })")) ==
          "line 1: \"hello.n\" has no \"default\" that's text, a number, true, false or a list of texts");
    CHECK(problemIn(withSetting(R"("hello.n": { "default": 5, "maximum": 3 })")) ==
          "line 1: \"default\" must be a number up to 3");
    CHECK(problemIn(R"({ "name": "H", "api": 1, "assembly": "H.dll", "id": "other" })") ==
          "line 1: \"id\" isn't \"hello\"");
}

TEST_CASE("plugins: their settings in the user's and the project's file")
{
    std::filesystem::path folder = std::filesystem::temp_directory_path() / "osmium-plugin-settings-test";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder / "project" / ".osmium");
    std::ofstream(folder / "settings.json") << R"({ "hello.text": "mine",
        "hello.texd": "?",
        "hello.number": "no",
        "gone.away": 1,
        "editor.fontSise": 1,
        "hello.own": 2 })";
    std::ofstream(folder / "project" / ".osmium" / "settings.json") << R"({ "hello.text": "theirs",
        "hello.own": 3 })";
    UserFiles files(folder);
    CHECK(files.loadSettings().empty()); // it isn't known yet which plugins there are
    CHECK(files.setProject(folder / "project").empty());
    auto setting = [](const char* name, Json normal, bool forProjects) {
        PluginSetting made;
        made.name = name;
        made.normal = std::move(normal);
        made.forProjects = forProjects;
        return made;
    };
    std::vector<PluginSettings> all = {
        {"hello",
         {setting("hello.text", Json("normal"), true), setting("hello.number", Json(7.0), false),
          setting("hello.own", Json(1.0), false)}}};
    std::vector<std::string> expected = {
        "settings.json, line 2: there's no setting called \"hello.texd\"",
        "settings.json, line 3: \"hello.number\" must be a number",
        "settings.json, line 5: there's no setting called \"editor.fontSise\"",
        ".osmium/settings.json, line 2: \"hello.own\" can't be set for a project, only in your own settings"};
    CHECK(files.setPluginSettings(all) == expected);
    CHECK(files.setPluginSettings(all).empty()); // told already
    CHECK(files.loadSettings() == expected);     // but the file may have been saved again
    REQUIRE(files.pluginValues().size() == 3);
    CHECK(*files.pluginValues()[0].second.string() == "theirs");
    CHECK(*files.pluginValues()[1].second.number() == 7);
    CHECK(*files.pluginValues()[2].second.number() == 2);
    std::filesystem::remove_all(folder);
}
