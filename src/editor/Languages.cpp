#include "editor/Languages.h"

#include "core/File.h"
#include "core/Json.h"
#include "editor/UserFiles.h"

#include <algorithm>
#include <format>
#include <optional>
#include <system_error>
#include <utility>

namespace osmium::editor {

namespace {

std::shared_ptr<const Language> builtIn(const BuiltInLanguage& known)
{
    auto language = std::make_shared<Language>();
    language->name = known.name;
    if (Result<Json> json = Json::parse(known.file))
    {
        readLanguage(*json, *language); // a test sees to it that there are no mistakes
    }
    return language;
}

} // namespace

Languages::Languages()
{
    load({});
}

std::vector<std::string> Languages::load(const std::filesystem::path& folder)
{
    std::vector<std::filesystem::path> files;
    std::error_code error; // there's no such folder, most likely
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
    {
        if (it->path().extension() == ".json")
        {
            files.push_back(it->path());
        }
    }
    std::ranges::sort(files);

    std::vector<std::string> problems;
    std::vector<Entry> loaded;
    for (const std::filesystem::path& path : files)
    {
        std::string name = pathText(path.stem());
        std::optional<Json> json = readUserFile(path, problems);
        if (!json)
        {
            // The version before, if there was one.
            auto before = std::ranges::find_if(
                entries, [&](const Entry& entry) { return !entry.isBuiltIn && entry.language->name == name; });
            if (before != entries.end())
            {
                loaded.push_back(*before);
            }
            continue;
        }
        auto language = std::make_shared<Language>();
        language->name = name;
        for (const std::string& problem : readLanguage(*json, *language))
        {
            problems.push_back(std::format("{}, {}", pathText(path.filename()), problem));
        }
        // One that doesn't say anything about a server, as it may be from
        // before there were any, has the built-in one's.
        auto known = std::ranges::find(builtInLanguages, name, &BuiltInLanguage::name);
        if (!json->find("server") && known != builtInLanguages.end())
        {
            language->server = builtIn(*known)->server;
        }
        loaded.push_back({.language = std::move(language)});
    }
    for (const BuiltInLanguage& known : builtInLanguages)
    {
        if (!std::ranges::any_of(loaded, [&](const Entry& entry) { return entry.language->name == known.name; }))
        {
            loaded.push_back({.language = builtIn(known), .isBuiltIn = true});
        }
    }
    entries = std::move(loaded);
    return problems;
}

size_t Languages::find(const std::filesystem::path& file) const
{
    std::string name = pathText(file.filename());
    auto fits = [&](const Entry& entry) {
        return std::ranges::any_of(entry.language->files,
                                   [&](const std::string& pattern) { return fitsPattern(name, pattern); });
    };
    return static_cast<size_t>(std::ranges::find_if(entries, fits) - entries.begin());
}

std::shared_ptr<Lexer> Languages::lexerFor(const std::filesystem::path& file)
{
    size_t number = find(file);
    if (number == entries.size())
    {
        return nullptr;
    }
    Entry& entry = entries[number];
    if (!entry.lexer)
    {
        entry.lexer = std::make_shared<Lexer>(entry.language);
    }
    return entry.lexer;
}

std::shared_ptr<const Language> Languages::languageFor(const std::filesystem::path& file) const
{
    size_t number = find(file);
    return number < entries.size() ? entries[number].language : nullptr;
}

Result<std::filesystem::path> Languages::fileFor(const std::filesystem::path& file,
                                                 const std::filesystem::path& folder) const
{
    if (size_t number = find(file); number < entries.size())
    {
        const std::string& known = entries[number].language->name;
        std::string text(languageFileHelp);
        for (const BuiltInLanguage& language : builtInLanguages)
        {
            text += language.name == known ? language.file : "";
        }
        return makeUserFile(folder / pathFromText(known + ".json"), text);
    }
    std::string name = pathText(file.filename());
    std::string extension = pathText(file.extension());
    std::string pattern = extension.size() > 1 ? "*" + extension : name;
    std::string own = extension.size() > 1 ? extension.substr(1) : name;
    return makeUserFile(folder / pathFromText(own + ".json"), newLanguageFile(pattern));
}

} // namespace osmium::editor
