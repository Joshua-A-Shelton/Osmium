#include "editor/PluginDescription.h"

#include "editor/Commands.h"

#include <algorithm>
#include <format>
#include <utility>

namespace osmium::editor {

namespace {

bool isPlain(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
}

std::string mistake(const Json& at, std::string_view what)
{
    return std::format("line {}: {}", at.line(), what);
}

bool isTexts(const Json& value)
{
    return value.array() && std::ranges::all_of(*value.array(), [](const Json& item) { return item.string(); });
}

// Whether it's one for a command or a setting of this plugin: "hello.greet".
bool belongsTo(std::string_view name, const std::string& plugin)
{
    return name.starts_with(plugin + ".") && name.size() > plugin.size() + 1 &&
           std::ranges::all_of(name.substr(plugin.size() + 1), [](char c) { return isPlain(c) || c == '.'; });
}

} // namespace

std::string wrongPluginName(std::string_view id, std::string_view what)
{
    if (id.empty() || !std::ranges::all_of(id, isPlain))
    {
        return std::format("{} may only have the letters A to Z, digits and \"-\"", what);
    }
    std::string lower(id);
    std::ranges::transform(lower, lower.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    if (isOwnCommand(lower + "."))
    {
        return std::format("Osmium's own commands begin with {}", what);
    }
    return "";
}

// --- Settings ---------------------------------------------------------------------

bool PluginSetting::takes(const Json& value) const
{
    if (normal.string())
    {
        return value.string() && (choices.empty() || std::ranges::contains(choices, *value.string()));
    }
    if (const double* number = value.number(); normal.number())
    {
        return number && *number >= minimum.value_or(*number) && *number <= maximum.value_or(*number);
    }
    return normal.boolean() ? value.boolean() != nullptr : isTexts(value);
}

std::string PluginSetting::expected() const
{
    if (!choices.empty())
    {
        std::string list;
        for (const std::string& choice : choices)
        {
            list += std::format("{}\"{}\"", list.empty() ? "" : &choice == &choices.back() ? " or " : ", ", choice);
        }
        return list;
    }
    if (normal.number())
    {
        return minimum && maximum ? std::format("a number from {} to {}", *minimum, *maximum)
               : minimum          ? std::format("a number from {}", *minimum)
               : maximum          ? std::format("a number up to {}", *maximum)
                                  : "a number";
    }
    return normal.string() ? "text" : normal.boolean() ? "true or false" : "a list of texts";
}

bool PluginSetting::operator==(const PluginSetting& other) const
{
    return name == other.name && normal.write() == other.normal.write() && description == other.description &&
           choices == other.choices && minimum == other.minimum && maximum == other.maximum &&
           forProjects == other.forProjects;
}

// Gives what's wrong with it, or "".
static std::string readSetting(const Json& file, PluginSetting& setting, std::vector<std::string>& unknown)
{
    if (!file.object())
    {
        return mistake(file, std::format("\"{}\" isn't a setting's description, in {{ }}", setting.name));
    }
    const Json* normal = file.find("default");
    if (!normal || !(normal->string() || normal->number() || normal->boolean() || isTexts(*normal)))
    {
        return mistake(normal ? *normal : file,
                       std::format("\"{}\" has no \"default\" that's text, a number, true, false or a list of texts",
                                   setting.name));
    }
    setting.normal = *normal;
    for (const auto& [key, value] : *file.object())
    {
        if (key == "description")
        {
            if (!value.string())
            {
                return mistake(value, "\"description\" isn't text");
            }
            setting.description = *value.string();
        }
        else if (key == "projects")
        {
            if (!value.boolean())
            {
                return mistake(value, "\"projects\" isn't true or false");
            }
            setting.forProjects = *value.boolean();
        }
        else if (key == "minimum" || key == "maximum")
        {
            if (!value.number() || !normal->number())
            {
                return mistake(value, std::format("\"{}\" must be a number, for a setting that's one", key));
            }
            (key == "minimum" ? setting.minimum : setting.maximum) = *value.number();
        }
        else if (key == "choices")
        {
            if (!isTexts(value) || value.array()->empty() || !normal->string())
            {
                return mistake(value, "\"choices\" must be a list of texts, for a setting that's text");
            }
            for (const Json& choice : *value.array())
            {
                setting.choices.push_back(*choice.string());
            }
        }
        else if (key != "default")
        {
            unknown.push_back(setting.name + ": " + key);
        }
    }
    return setting.takes(*normal) ? "" : mistake(*normal, std::format("\"default\" must be {}", setting.expected()));
}

// --- All of it --------------------------------------------------------------------

std::optional<PluginDescription> readPlugin(const Json& file, std::string_view id, std::string& problem,
                                            std::vector<std::string>& unknown)
{
    auto wrong = [&](const Json& at, std::string_view what) {
        problem = mistake(at, what);
        return std::nullopt;
    };
    if (!file.object())
    {
        return wrong(file, "expected a plugin's description, in { }");
    }
    PluginDescription plugin;
    plugin.id = id;
    const Json* name = file.find("name");
    if (!name || !name->string() || name->string()->empty())
    {
        return wrong(name ? *name : file, "\"name\" is missing, or isn't text");
    }
    plugin.name = *name->string();
    const Json* api = file.find("api");
    if (!api || !api->number() || *api->number() < 1 || *api->number() > 1e6 ||
        *api->number() != static_cast<int>(*api->number()))
    {
        return wrong(api ? *api : file, "\"api\" is missing, or isn't a whole number from 1");
    }
    plugin.api = static_cast<int>(*api->number());
    if (plugin.api > pluginApi)
    {
        return plugin; // what the rest means may have changed
    }

    for (const auto& [key, value] : *file.object())
    {
        std::string* text = key == "version"       ? &plugin.version
                            : key == "author"      ? &plugin.author
                            : key == "description" ? &plugin.description
                            : key == "assembly"    ? &plugin.assembly
                                                   : nullptr;
        if (text)
        {
            if (!value.string())
            {
                return wrong(value, std::format("\"{}\" isn't text", key));
            }
            *text = *value.string();
        }
        else if (key != "name" && key != "api" && key != "commands" && key != "settings" && key != "id")
        {
            unknown.push_back(key);
        }
    }
    if (const Json* itsId = file.find("id"); itsId && (!itsId->string() || *itsId->string() != id))
    {
        return wrong(*itsId, std::format("\"id\" isn't \"{}\"", id));
    }
    if (plugin.assembly.empty())
    {
        return wrong(file, "\"assembly\" is missing");
    }
    if (plugin.assembly.find_first_of("/\\:") != std::string::npos)
    {
        return wrong(*file.find("assembly"), "\"assembly\" isn't the name of a file in the plugin's folder");
    }

    const Json* commands = file.find("commands");
    if (commands && !commands->object())
    {
        return wrong(*commands, "\"commands\" isn't a list of names, in { }");
    }
    for (const auto& [commandName, value] : commands ? *commands->object() : Json::Object())
    {
        PluginCommand command = {.name = commandName, .title = {}, .keys = {}, .context = {}};
        if (!belongsTo(commandName, plugin.id))
        {
            return wrong(value, std::format("\"{}\" isn't a name for a command of this plugin, such as \"{}.run\"",
                                            commandName, plugin.id));
        }
        if (std::ranges::contains(plugin.commands, commandName, &PluginCommand::name))
        {
            return wrong(value, std::format("\"{}\" is there twice", commandName));
        }
        if (!value.object())
        {
            return wrong(value, std::format("\"{}\" isn't a command's description, in {{ }}", commandName));
        }
        for (const auto& [key, field] : *value.object())
        {
            if (key != "title" && key != "keys" && key != "context")
            {
                unknown.push_back(commandName + ": " + key);
                continue;
            }
            if (!field.string())
            {
                return wrong(field, std::format("\"{}\" isn't text", key));
            }
            if (key == "title")
            {
                command.title = *field.string();
            }
            else if (key == "context")
            {
                command.context = *field.string();
                if (!isKeyContext(command.context))
                {
                    return wrong(field, std::format("unknown context \"{}\"", command.context));
                }
            }
            else if (std::optional<std::vector<ui::KeyStroke>> keys = ui::parseKeys(*field.string()))
            {
                command.keys = std::move(*keys);
            }
            else
            {
                return wrong(field, std::format("\"{}\" isn't a shortcut", *field.string()));
            }
        }
        if (command.title.empty())
        {
            return wrong(value, std::format("\"{}\" has no \"title\"", commandName));
        }
        plugin.commands.push_back(std::move(command));
    }

    const Json* settings = file.find("settings");
    if (settings && !settings->object())
    {
        return wrong(*settings, "\"settings\" isn't a list of names, in { }");
    }
    for (const auto& [settingName, value] : settings ? *settings->object() : Json::Object())
    {
        if (!belongsTo(settingName, plugin.id))
        {
            return wrong(value, std::format("\"{}\" isn't a name for a setting of this plugin, such as \"{}.size\"",
                                            settingName, plugin.id));
        }
        if (std::ranges::contains(plugin.settings, settingName, &PluginSetting::name))
        {
            return wrong(value, std::format("\"{}\" is there twice", settingName));
        }
        PluginSetting setting = {
            .name = settingName, .normal = Json(), .description = {}, .choices = {}, .minimum = {}, .maximum = {}};
        if (problem = readSetting(value, setting, unknown); !problem.empty())
        {
            return std::nullopt;
        }
        plugin.settings.push_back(std::move(setting));
    }
    return plugin;
}

} // namespace osmium::editor
