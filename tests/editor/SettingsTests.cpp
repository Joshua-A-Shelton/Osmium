#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Settings.h"
#include "editor/Theme.h"
#include "editor/UserFiles.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace osmium::editor;
using osmium::Json;
using Problems = std::vector<std::string>;

namespace {

Json parsed(std::string_view text)
{
    auto json = Json::parse(text);
    INFO(text);
    REQUIRE(json.has_value());
    return *json;
}

Problems settingsFrom(std::string_view text, Settings& settings)
{
    return readSettings(parsed(text), settings);
}

Problems themeFrom(std::string_view text, Theme& theme)
{
    return readTheme(parsed(text), theme);
}

// Takes out the "// " in front of lines that hold an entry, as a user would.
std::string uncommented(std::string text)
{
    size_t at = 0;
    while ((at = text.find("    // \"", at)) != std::string::npos)
    {
        size_t end = text.find('\n', at);
        if (text.substr(at, end - at).find("\": ") != std::string::npos)
        {
            text.erase(at + 4, 3);
        }
        ++at;
    }
    return text;
}

// WCAG's contrast ratio, 1 to 21.
double contrast(osmium::render::Color a, osmium::render::Color b)
{
    auto luminance = [](osmium::render::Color c) {
        auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b);
    };
    double light = std::max(luminance(a), luminance(b));
    double dark = std::min(luminance(a), luminance(b));
    return (light + 0.05) / (dark + 0.05);
}

struct Folder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-user-files-test";
    Folder()
    {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path / "themes");
    }
    ~Folder()
    {
        std::filesystem::remove_all(path);
    }
    void write(const std::string& name, const std::string& text) const
    {
        std::ofstream(path / name, std::ios::binary) << text;
    }
};

std::string background(const UserFiles& files)
{
    return colorText(files.theme().background);
}
const std::string darkBackground = colorText(darkTheme().background);
const std::string lightBackground = colorText(lightTheme().background);

} // namespace

TEST_CASE("settings: read onto what's there")
{
    Settings settings;
    CHECK(settingsFrom(R"({"editor.fontSize": 15.5, "theme": "light", "editor.caretBlink": false})", settings).empty());
    CHECK(settings.fontSize == 15.5);
    CHECK(settings.theme == "light");
    CHECK(!settings.caretBlink);
    CHECK(settings.tabWidth == 4);
    // Another layer changes only what it mentions.
    CHECK(settingsFrom(R"({"editor.tabWidth": 8})", settings).empty());
    CHECK(settings.tabWidth == 8);
    CHECK(settings.fontSize == 15.5);
}

TEST_CASE("settings: mistakes are reported, and the rest still counts")
{
    Settings settings;
    Problems problems = settingsFrom(R"({
        "editor.fontSize": 500,
        "editor.tabWidth": 2.5,
        "editor.caretBlink": 1,
        "fontsize": 12,
        "theme": null,
        "editor.lineHeight": 1.5
    })", settings);
    CHECK(problems == Problems{
                          "line 2: \"editor.fontSize\" must be a number from 6 to 72",
                          "line 3: \"editor.tabWidth\" must be a whole number from 1 to 16",
                          "line 4: \"editor.caretBlink\" must be true or false",
                          "line 5: there's no setting called \"fontsize\"",
                          "line 6: \"theme\" must be the name of a theme",
                      });
    Settings expected;
    expected.lineHeight = 1.5;
    CHECK(settings == expected);
    CHECK(settingsFrom("[]", settings).size() == 1);
    // It may be a plugin's: PluginsTests.cpp.
    CHECK(settingsFrom(R"({ "editor.fontsize": 12 })", settings).empty());
}

TEST_CASE("settings: a new file changes nothing, and what it lists are the defaults")
{
    Settings settings;
    CHECK(settingsFrom(newSettingsFile(), settings).empty());
    CHECK(settings == Settings{});
    std::string all = uncommented(newSettingsFile());
    CHECK(parsed(all).object()->size() == 18);
    settings = {"x", "x", "x", "x", "x", 20, 2, 2, false, false, 0, true};
    CHECK(settingsFrom(all, settings).empty());
    CHECK(settings == Settings{});
}

TEST_CASE("theme: colors as text")
{
    CHECK(colorText(*parseColor("#1e90ff")) == "#1E90FF");
    CHECK(colorText(*parseColor("#1E90FF80")) == "#1E90FF80");
    CHECK(colorText(*parseColor("#1E90FFFF")) == "#1E90FF");
    for (const char* bad : {"", "#", "1E90FF", "#1E90F", "#1E90FG", "#-E90FF", "#1E90FF8", "#1E90FF800", "red"})
    {
        INFO(bad);
        CHECK(!parseColor(bad));
    }
}

TEST_CASE("theme: a file changes its base")
{
    Theme theme;
    CHECK(themeFrom(R"({"accent": "#FF0000", "base": "light"})", theme).empty()); // base counts first
    CHECK(colorText(theme.accent) == "#FF0000");
    CHECK(colorText(theme.background) == lightBackground);
    CHECK(themeFrom("{}", theme).empty());
    CHECK(colorText(theme.background) == darkBackground);
    CHECK(themeFrom(R"({"base": "blue",
        "text": "red",
        "colour": "#FFFFFF"})", theme) ==
          Problems{"line 1: \"base\" must be \"dark\" or \"light\"",
                   "line 2: \"text\" must be a color such as \"#1E90FF\"",
                   "line 3: there's no color called \"colour\""});
}

TEST_CASE("theme: a new file is its base, with every color listed")
{
    for (std::string name : {"dark", "light"})
    {
        INFO(name);
        Theme theme;
        CHECK(themeFrom(newThemeFile("mine", name), theme).empty());
        CHECK(colorText(theme.background) == colorText(builtInTheme(name)->background));
        std::string all = uncommented(newThemeFile("mine", name));
        CHECK(parsed(all).object()->size() == themeColors().size() + 1);
        CHECK(themeFrom(all, theme).empty());
        for (const ThemeColor& color : themeColors())
        {
            CHECK(colorText(theme.*color.color) == colorText((*builtInTheme(name)).*color.color));
        }
    }
    CHECK(themeColors().size() == sizeof(Theme) / sizeof(osmium::render::Color)); // none left out
}

TEST_CASE("theme: the built-in ones are readable")
{
    for (const Theme& t : {darkTheme(), lightTheme()})
    {
        INFO(colorText(t.background));
        for (auto behind : {t.background, t.panel, t.popup, t.selection, t.hover})
        {
            INFO(colorText(behind));
            CHECK(contrast(t.text, behind) >= 7);
            CHECK(contrast(t.mutedText, behind) >= 4);
        }
        CHECK(contrast(t.faintText, t.gutter) >= 3);
        CHECK(contrast(t.faintText, t.panel) >= 3);
        CHECK(contrast(t.accent, t.popup) >= 4.5);
        CHECK(contrast(t.accent, t.selection) >= 4);
        CHECK(contrast(t.error, t.panel) >= 4.5);
        CHECK(contrast(t.warning, t.panel) >= 4.5);
        for (auto part : {t.comment, t.keyword, t.type, t.function, t.string, t.escape, t.number, t.directive})
        {
            INFO(colorText(part));
            CHECK(contrast(part, t.background) >= 4.5);
            CHECK(contrast(part, t.selection) >= 3);
            CHECK(contrast(part, t.match) >= 3);
        }
        CHECK(contrast(t.titleText, t.titleBar) >= 7);
        CHECK(contrast(t.inactiveTitleText, t.inactiveTitleBar) >= 4);
    }
}

TEST_CASE("user files: nothing there means the defaults")
{
    Folder folder;
    for (const std::filesystem::path& path : {folder.path, folder.path / "missing", std::filesystem::path()})
    {
        UserFiles files(path);
        CHECK(files.loadKeys().empty());
        CHECK(files.loadSettings().empty());
        CHECK(files.settings() == Settings{});
        CHECK(!files.keymap().bindings().empty());
        CHECK(background(files) == darkBackground);
    }
    CHECK(!UserFiles("").settingsFile());
}

TEST_CASE("user files: the theme follows the system, or the settings")
{
    Folder folder;
    UserFiles files(folder.path);
    CHECK(files.setSystemDark(false).empty());
    CHECK(background(files) == lightBackground);
    CHECK(files.setSystemDark(true).empty());
    CHECK(background(files) == darkBackground);

    folder.write("themes/sepia.json", R"({"base": "light", "background": "#F4ECD8"})");
    folder.write("settings.json", R"({"theme.light": "sepia"})");
    CHECK(files.loadSettings().empty());
    CHECK(background(files) == darkBackground);
    CHECK(files.setSystemDark(false).empty());
    CHECK(background(files) == "#F4ECD8");

    folder.write("settings.json", R"({"theme": "dark"})");
    CHECK(files.loadSettings().empty());
    CHECK(background(files) == darkBackground); // though the system is light

    folder.write("settings.json", R"({"theme": "gone"})");
    CHECK(files.loadSettings() == Problems{"There's no theme called \"gone\" in the themes folder"});
    CHECK(background(files) == lightBackground); // the system's
    folder.write("settings.json", R"({"theme": "../settings"})");
    CHECK(files.loadSettings().size() == 1);
}

TEST_CASE("user files: the desktop's own colors, unless the settings name a theme")
{
    Folder folder;
    UserFiles files(folder.path);
    files.setSystemDark(true);
    CHECK(!files.showsDesktopTheme());
    Theme own = darkTheme();
    own.background = *parseColor("#0B0B0A");
    CHECK(files.setDesktopTheme(own).empty());
    CHECK(files.showsDesktopTheme());
    CHECK(background(files) == "#0B0B0A");
    files.setSystemDark(false); // the desktop's colors are what they are
    CHECK(background(files) == "#0B0B0A");

    // A theme of one's own that starts from it has its colors.
    auto made = files.themeFile();
    REQUIRE(made);
    CHECK(made->filename() == "my-desktop.json");
    folder.write("settings.json", R"({"theme": "my-desktop"})");
    CHECK(files.loadSettings().empty());
    CHECK(background(files) == "#0B0B0A");
    CHECK(colorText(files.theme().text) == colorText(darkTheme().text));
    CHECK(!files.showsDesktopTheme());

    folder.write("settings.json", R"({"theme.light": "light"})");
    CHECK(files.loadSettings().empty());
    CHECK(background(files) == lightBackground);
    CHECK(!files.showsDesktopTheme());
    files.setSystemDark(true);
    CHECK(files.showsDesktopTheme());
    files.setDesktopTheme(std::nullopt);
    CHECK(background(files) == darkBackground);
    CHECK(!files.showsDesktopTheme());
}

TEST_CASE("user files: one that can't be read keeps what there was")
{
    Folder folder;
    UserFiles files(folder.path);
    folder.write("settings.json", R"({"theme": "mine", "editor.tabWidth": 2})");
    folder.write("themes/mine.json", R"({"background": "#101010"})");
    folder.write("keys.json", R"([{"keys": "Ctrl+Q", "command": "file.close"}])");
    CHECK(files.loadSettings().empty());
    CHECK(files.loadKeys().empty());
    size_t bindings = files.keymap().bindings().size();

    folder.write("settings.json", "{ \"theme\": ");
    folder.write("themes/mine.json", "{ oops");
    folder.write("keys.json", "[ {");
    CHECK(files.loadSettings() == Problems{"settings.json, line 1, column 12: expected a value",
                                           "mine.json, line 1, column 3: expected a name in quotes"});
    CHECK(files.loadKeys().size() == 1);
    CHECK(files.settings().tabWidth == 2);
    CHECK(background(files) == "#101010");
    CHECK(files.keymap().bindings().size() == bindings);

    std::filesystem::remove(folder.path / "settings.json");
    CHECK(files.loadSettings().empty());
    CHECK(files.settings() == Settings{}); // gone is not the same as broken
}

TEST_CASE("user files: made when they're first edited, and recognized when saved")
{
    Folder real;
    std::filesystem::path link = real.path.parent_path() / "osmium-user-files-link";
    std::error_code error;
    std::filesystem::remove(link);
    std::filesystem::create_directory_symlink(real.path, link, error);
    UserFiles files(error ? real.path : link); // through a symlink, where that's allowed
    auto settings = files.settingsFile();
    auto keys = files.keysFile();
    auto theme = files.themeFile();
    REQUIRE((settings && keys && theme));
    CHECK(theme->filename() == "my-dark.json");
    CHECK(files.loadSettings().empty());
    CHECK(files.loadKeys().empty());
    CHECK(files.kindOf(real.path / "settings.json") == UserFiles::Kind::Settings);
    CHECK(files.kindOf(real.path / "themes/my-dark.json") == UserFiles::Kind::Settings);
    CHECK(files.kindOf(real.path / "keys.json") == UserFiles::Kind::Keys);
    CHECK(files.kindOf(real.path / "other.json") == UserFiles::Kind::None);

    // An existing file is opened as it is.
    real.write("settings.json", R"({"theme": "my-dark"})");
    REQUIRE(files.settingsFile());
    CHECK(files.loadSettings().empty());
    CHECK(files.settings().theme == "my-dark");
    CHECK(files.themeFile()->filename() == "my-dark.json");
    std::filesystem::remove(link);
}

TEST_CASE("settings: who draws the title bar")
{
    Settings settings;
    CHECK(settings.ownTitleBar);
    CHECK(settingsFrom(R"({"window.titleBar": "system"})", settings).empty());
    CHECK(!settings.ownTitleBar);
    CHECK(settingsFrom(R"({"window.titleBar": "gnome"})", settings).size() == 1);
    CHECK(!settings.ownTitleBar); // a mistake changes nothing
    CHECK(settingsFrom(R"({"window.titleBar": "osmium"})", settings).empty());
    CHECK(settings.ownTitleBar);
}

TEST_CASE("user files: a project's settings go on top, but only those about editing")
{
    Folder folder;
    std::filesystem::path project = folder.path / "project";
    std::filesystem::create_directories(project / ".osmium");
    folder.write("settings.json", R"({"editor.tabWidth": 3, "editor.fontSize": 20})");
    folder.write("project/.osmium/settings.json", R"({"editor.tabWidth": 8, "theme": "light"})");
    UserFiles files(folder.path);
    CHECK(files.loadSettings().empty());
    CHECK(files.settings().tabWidth == 3);
    CHECK(files.setProject(project) ==
          Problems{".osmium/settings.json, line 1: \"theme\" can't be set for a project, only in your own settings"});
    CHECK(files.settings().tabWidth == 8);
    CHECK(files.settings().fontSize == 20);
    CHECK(files.settings().theme == "system");
    CHECK(files.kindOf(project / ".osmium" / "settings.json") == UserFiles::Kind::Settings);
    // A slip while editing it changes nothing.
    folder.write("project/.osmium/settings.json", R"({"editor.tabWidth": )");
    CHECK(files.loadSettings().size() == 1);
    CHECK(files.settings().tabWidth == 8);
    std::filesystem::remove(project / ".osmium" / "settings.json");
    CHECK(files.loadSettings().empty());
    CHECK(files.settings().tabWidth == 3);
    // A new one is valid, and changes nothing.
    CHECK(files.projectSettingsFile() == project / ".osmium" / "settings.json");
    CHECK(files.loadSettings().empty());
    CHECK(files.settings().tabWidth == 3);
    // It can turn servers off, but not on.
    folder.write("project/.osmium/settings.json", R"({"languages.servers": false})");
    CHECK(files.loadSettings().empty());
    CHECK_FALSE(files.settings().languageServers);
    folder.write("project/.osmium/settings.json", R"({"languages.servers": true})");
    CHECK(files.loadSettings().empty());
    CHECK(files.settings().languageServers);
    folder.write("settings.json", R"({"languages.servers": false})");
    CHECK(files.loadSettings().empty());
    CHECK_FALSE(files.settings().languageServers);
    files.setProject({});
    CHECK(files.kindOf(project / ".osmium" / "settings.json") == UserFiles::Kind::None);
}

TEST_CASE("user files: can have a byte order mark, or be UTF-16")
{
    using namespace std::string_view_literals;
    Folder folder;
    UserFiles files(folder.path);
    folder.write("settings.json", "\xEF\xBB\xBF{\"editor.tabWidth\": 7}");
    CHECK(files.loadSettings().empty());
    CHECK(files.settings().tabWidth == 7);
    folder.write("settings.json", std::string("\xFF\xFE{\0}\0"sv));
    CHECK(files.loadSettings().empty());
    CHECK(files.settings() == Settings{});
}
