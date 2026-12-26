#include "editor/UserFiles.h"

#include "buffer/Encoding.h"
#include "core/File.h"
#include "core/Json.h"
#include "core/Log.h"
#include "editor/Commands.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <utility>

namespace osmium::editor {

namespace {

std::string nameText(const std::filesystem::path& path)
{
    return pathText(path.filename());
}

bool isThere(const std::filesystem::path& path)
{
    std::error_code ignored;
    return std::filesystem::exists(path, ignored);
}

void addProblems(const std::filesystem::path& path, const std::vector<std::string>& found,
                 std::vector<std::string>& problems)
{
    for (const std::string& problem : found)
    {
        problems.push_back(std::format("{}, {}", nameText(path), problem));
    }
}

} // namespace

std::optional<Json> readUserFile(const std::filesystem::path& path, std::vector<std::string>& problems)
{
    Result<std::vector<std::byte>> bytes = readFile(path);
    if (!bytes)
    {
        problems.push_back(sentence(bytes.error().message));
        return std::nullopt;
    }
    std::string_view raw(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    std::string converted;
    Result<Json> json = Json::parse(buffer::decode(raw, buffer::encodingOf(raw), converted));
    if (!json)
    {
        problems.push_back(std::format("{}, {}", nameText(path), json.error().message));
        return std::nullopt;
    }
    return std::move(*json);
}

Result<std::filesystem::path> makeUserFile(std::filesystem::path path, const std::string& contents)
{
    if (!isThere(path))
    {
        std::error_code ignored; // writing the file will say what's wrong
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::array<std::string_view, 1> pieces = {contents};
        if (Result<void> written = writeFile(path, pieces); !written)
        {
            return std::unexpected(written.error());
        }
    }
    return path;
}

UserFiles::UserFiles(std::filesystem::path configFolder)
    : folder(std::move(configFolder)), currentTheme(darkTheme()), loadedTheme("dark"), currentKeymap(defaultKeymap())
{
}

std::vector<std::string> UserFiles::setPluginCommands(std::vector<PluginCommand> commands)
{
    pluginCommands = std::move(commands);
    return loadKeys();
}

ui::Keymap UserFiles::builtInKeys() const
{
    ui::Keymap keymap = defaultKeymap();
    for (const PluginCommand& command : pluginCommands)
    {
        if (command.keys.empty())
        {
            continue;
        }
        if (const ui::KeyBinding* taken = keymap.conflict(command.keys, command.context))
        {
            logWarning("{} doesn't get {}, which is the key of {}", command.name, ui::keysText(command.keys), taken->command);
            continue;
        }
        keymap.add({command.keys, command.context, command.name});
    }
    return keymap;
}

void UserFiles::findLostKeys()
{
    keysLost.clear();
    for (const PluginCommand& command : pluginCommands)
    {
        std::string_view context = command.context;
        const ui::KeyBinding* taken = command.keys.empty() ? nullptr : currentKeymap.conflict(command.keys, context);
        // The user's own may be in the way too: of all the keys, or the first few.
        for (size_t count = 1; count <= command.keys.size(); ++count)
        {
            const ui::KeyBinding* found =
                currentKeymap.find(std::span(command.keys).first(count), std::span(&context, 1));
            taken = found && found->keys.size() == count ? found : taken;
            if (taken == found && found && found->command != command.name)
            {
                break;
            }
        }
        if (taken && taken->command != command.name)
        {
            bool hasOther = !currentKeymap.keysFor(command.name, std::span(&context, 1)).empty();
            keysLost.push_back({command.name, command.keys, taken->command, hasOther});
        }
    }
}

std::vector<std::string> UserFiles::loadKeys()
{
    std::vector<std::string> problems;
    std::filesystem::path path = folder / "keys.json";
    if (folder.empty() || !isThere(path))
    {
        currentKeymap = builtInKeys();
        findLostKeys();
        return problems;
    }
    if (std::optional<Json> json = readUserFile(path, problems))
    {
        currentKeymap = builtInKeys();
        // One that isn't Osmium's may be of a plugin that's off, or gone.
        auto isCommand = [](std::string_view name) {
            return findCommand(name) || (name.contains('.') && !isOwnCommand(name));
        };
        addProblems(path, ui::readKeyFile(*json, currentKeymap, isCommand, isKeyContext), problems);
        for (const ui::KeyBinding& binding : currentKeymap.bindings())
        {
            if (!findCommand(binding.command) &&
                !std::ranges::contains(pluginCommands, binding.command, &PluginCommand::name))
            {
                logInfo("keys.json has a key for {}, which no plugin that's on has", binding.command);
            }
        }
        findLostKeys();
    }
    return problems;
}

std::vector<std::string> UserFiles::setPluginSettings(std::vector<PluginSettings> settings)
{
    pluginSettings = std::move(settings);
    return applyPluginSettings();
}

std::vector<std::string> UserFiles::applyPluginSettings()
{
    currentPluginValues.clear();
    if (!pluginSettings)
    {
        return {};
    }
    for (const PluginSettings& plugin : *pluginSettings)
    {
        for (const PluginSetting& setting : plugin.settings)
        {
            currentPluginValues.emplace_back(setting.name, setting.normal);
        }
    }
    std::vector<std::string> problems;
    auto read = [&](const std::optional<Json>& file, SettingsOf whose, std::string_view name) {
        for (const std::string& problem :
             file ? readPluginSettings(*file, *pluginSettings, currentPluginValues, whose) : std::vector<std::string>())
        {
            problems.push_back(std::format("{}, {}", name, problem));
        }
    };
    read(settingsFileRead, SettingsOf::User, "settings.json");
    read(projectSettings, SettingsOf::Project, ".osmium/settings.json");
    std::vector<std::string> before = std::exchange(toldOfPlugins, problems);
    std::erase_if(problems, [&](const std::string& problem) { return std::ranges::contains(before, problem); });
    return problems;
}

std::vector<std::string> UserFiles::loadSettings()
{
    std::vector<std::string> problems;
    std::filesystem::path path = folder / "settings.json";
    if (folder.empty() || !isThere(path))
    {
        userSettings = {};
        settingsFileRead.reset();
    }
    else if (std::optional<Json> json = readUserFile(path, problems))
    {
        userSettings = {};
        addProblems(path, readSettings(*json, userSettings), problems);
        settingsFileRead = std::move(json);
        toldOfPlugins.clear(); // it's been changed, or the user asks again
    }
    currentSettings = userSettings;
    std::filesystem::path projectPath = projectSettingsPath();
    bool isNew = false;
    if (project.empty() || !isThere(projectPath))
    {
        projectSettings.reset();
    }
    else if (std::optional<Json> json = readUserFile(projectPath, problems))
    {
        projectSettings = std::move(json);
        isNew = true;
    }
    if (projectSettings)
    {
        std::vector<std::string> found = readSettings(*projectSettings, currentSettings, SettingsOf::Project);
        if (!isNew)
        {
            found.clear(); // they're about the version before, and have been told
        }
        // Named in full, as the user's has the same name.
        for (const std::string& problem : found)
        {
            problems.push_back(std::format(".osmium/settings.json, {}", problem));
        }
    }
    std::ranges::move(applyPluginSettings(), std::back_inserter(problems));
    std::ranges::move(loadTheme(), std::back_inserter(problems));
    return problems;
}

std::filesystem::path UserFiles::projectSettingsPath() const
{
    return project / ".osmium" / "settings.json";
}

std::vector<std::string> UserFiles::setProject(const std::filesystem::path& path)
{
    project = path;
    projectSettings.reset();
    return loadSettings();
}

std::vector<std::string> UserFiles::setSystemDark(bool dark)
{
    systemDark = dark;
    return loadTheme();
}

std::vector<std::string> UserFiles::setDesktopTheme(std::optional<Theme> theme)
{
    desktopTheme = theme;
    return loadTheme();
}

std::optional<Theme> UserFiles::knownTheme(std::string_view name) const
{
    if (name == "desktop")
    {
        return desktopTheme ? desktopTheme : builtInTheme(systemDark ? "dark" : "light");
    }
    return builtInTheme(name);
}

std::string UserFiles::themeName() const
{
    return currentSettings.theme != "system" ? currentSettings.theme
           : systemDark                      ? currentSettings.darkTheme
                                             : currentSettings.lightTheme;
}

std::filesystem::path UserFiles::themePath(std::string_view name) const
{
    std::u8string file(name.begin(), name.end());
    return folder / "themes" / (file + u8".json");
}

std::vector<std::string> UserFiles::loadTheme()
{
    std::vector<std::string> problems;
    std::string name = themeName();
    if (std::optional<Theme> known = knownTheme(name))
    {
        currentTheme = *known;
        loadedTheme = name;
        return problems;
    }
    // A name, not a path to somewhere else.
    bool isName = !name.empty() && name.find_first_of("/\\") == std::string::npos;
    if (folder.empty() || !isName || !isThere(themePath(name)))
    {
        problems.push_back(std::format("There's no theme called \"{}\" in the themes folder", name));
    }
    else if (std::optional<Json> json = readUserFile(themePath(name), problems))
    {
        addProblems(themePath(name), readTheme(*json, currentTheme), problems);
        loadedTheme = name;
        return problems;
    }
    if (loadedTheme != name) // else the one that's there is its last good version
    {
        loadedTheme = "desktop";
        currentTheme = *knownTheme(loadedTheme);
    }
    return problems;
}

std::filesystem::path UserFiles::languagesFolder() const
{
    return folder.empty() ? folder : folder / "languages";
}

UserFiles::Kind UserFiles::kindOf(const std::filesystem::path& path) const
{
    // Compared as files, not as text: the folder may be a symlink.
    std::error_code ignored;
    if (!project.empty() && std::filesystem::equivalent(path, projectSettingsPath(), ignored))
    {
        return Kind::Settings;
    }
    if (folder.empty())
    {
        return Kind::None;
    }
    if (std::filesystem::equivalent(path, folder / "keys.json", ignored))
    {
        return Kind::Keys;
    }
    if (std::filesystem::equivalent(path.parent_path(), languagesFolder(), ignored))
    {
        return Kind::Languages;
    }
    bool isSettings = std::filesystem::equivalent(path, folder / "settings.json", ignored) ||
                      std::filesystem::equivalent(path.parent_path(), folder / "themes", ignored);
    // The theme in use may itself be a symlink to somewhere else.
    std::string theme = themeName();
    bool isTheme = !knownTheme(theme) && std::filesystem::equivalent(path, themePath(theme), ignored);
    return isSettings || isTheme ? Kind::Settings : Kind::None;
}

Result<std::filesystem::path> UserFiles::makeOwn(std::filesystem::path path, const std::string& contents) const
{
    if (folder.empty())
    {
        return fail(ErrorCode::FileSystem, "there's no home folder to keep it in");
    }
    return makeUserFile(std::move(path), contents);
}

Result<std::filesystem::path> UserFiles::projectSettingsFile() const
{
    return makeUserFile(projectSettingsPath(), newSettingsFile(SettingsOf::Project));
}

Result<std::filesystem::path> UserFiles::keysFile() const
{
    return makeOwn(folder / "keys.json", newKeyFile());
}

Result<std::filesystem::path> UserFiles::settingsFile() const
{
    return makeOwn(folder / "settings.json", newSettingsFile());
}

Result<std::filesystem::path> UserFiles::languageFile(const std::filesystem::path& file) const
{
    if (folder.empty())
    {
        return fail(ErrorCode::FileSystem, "there's no home folder to keep it in");
    }
    return knownLanguages.fileFor(file, languagesFolder());
}

Result<std::filesystem::path> UserFiles::themeFile() const
{
    std::string name = themeName();
    if (name.empty() || name.find_first_of("/\\") != std::string::npos)
    {
        name = loadedTheme;
    }
    if (name == "desktop" && !desktopTheme)
    {
        name = systemDark ? "dark" : "light"; // which is what it is
    }
    std::optional<Theme> known = knownTheme(name);
    if (!known)
    {
        std::string_view base = systemDark ? "dark" : "light";
        return makeOwn(themePath(name), newThemeFile(name, base));
    }
    // What's lighter in it, the text or what's behind?
    auto brightness = [](render::Color color) { return color.r + color.g + color.b; };
    std::string_view base = brightness(known->text) > brightness(known->background) ? "dark" : "light";
    name = "my-" + name;
    return makeOwn(themePath(name), newThemeFile(name, base, *known));
}

} // namespace osmium::editor
