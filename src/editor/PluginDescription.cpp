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

} // namespace

std::string wrongPluginName(std::string_view id)
{
    if (id.empty() || !std::ranges::all_of(id, isPlain))
    {
        return "its folder's name may only have the letters A to Z, digits and \"-\"";
    }
    std::string lower(id);
    std::ranges::transform(lower, lower.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    if (isOwnCommand(lower + "."))
    {
        return "Osmium's own commands begin with its folder's name";
    }
    return "";
}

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
        else if (key != "name" && key != "api" && key != "commands")
        {
            unknown.push_back(key);
        }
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
        std::string_view rest = commandName;
        if (!rest.starts_with(plugin.id + ".") || rest.size() == plugin.id.size() + 1 ||
            !std::ranges::all_of(rest.substr(plugin.id.size() + 1), [](char c) { return isPlain(c) || c == '.'; }))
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
    return plugin;
}

} // namespace osmium::editor
