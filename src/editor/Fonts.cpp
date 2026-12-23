#include "editor/Fonts.h"

#include "text/FontFinder.h"

#include <algorithm>
#include <format>
#include <optional>
#include <utility>

namespace osmium::editor {

Fonts::Fonts(text::Font bundledFont, std::vector<std::filesystem::path> fontFolders)
    : bundled(std::move(bundledFont)), folders(std::move(fontFolders))
{
}

text::Typeface Fonts::faceOf(const Choice& choice) const
{
    return choice.font ? text::Typeface(*choice.font, &bundled) : text::Typeface(bundled);
}

std::unique_ptr<text::Font> Fonts::find(std::span<const std::string> names, bool monospace, std::string& problem) const
{
    for (const std::string& name : names)
    {
        if (name == bundledName)
        {
            problem.clear();
            return nullptr;
        }
        std::optional<std::filesystem::path> file = text::findFont(folders, name);
        if (!file)
        {
            problem = std::format("There's no font called \"{}\"", name);
            continue;
        }
        Result<text::Font> font = text::Font::loadFile(*file);
        if (!font)
        {
            problem = std::format("The font \"{}\" can't be used: {}", name, font.error().message);
            continue;
        }
        if (monospace && !text::Typeface(*font).isMonospace())
        {
            problem = std::format("The font \"{}\" isn't monospace, which files' text needs", name);
            continue;
        }
        problem.clear();
        return std::make_unique<text::Font>(std::move(*font));
    }
    return nullptr;
}

std::vector<std::string> Fonts::load(const Settings& settings, std::span<const std::string> desktopFonts, bool& isNew)
{
    isNew = false;
    std::vector<std::string> problems;
    auto choose = [&](Choice& choice, std::vector<std::string> names, bool monospace, bool isTold) {
        if (names == choice.names)
        {
            return;
        }
        std::string problem;
        choice = {names, find(names, monospace, problem)};
        isNew = true;
        if (isTold && !problem.empty())
        {
            problems.push_back(std::move(problem));
        }
    };
    choose(forText, {settings.font}, true, true);
    bool isDesktop = settings.interfaceFont == "system";
    choose(forInterface,
           isDesktop ? std::vector<std::string>(desktopFonts.begin(), desktopFonts.end())
                     : std::vector<std::string>{settings.interfaceFont},
           false, !isDesktop); // nobody asked for the desktop's by name
    return problems;
}

std::string readDesktopFont(std::string_view kdeglobals)
{
    // "font=Noto Sans,10,-1,5,50,0,0,0,0,0", in the group [General].
    bool isGeneral = false;
    while (!kdeglobals.empty())
    {
        std::string_view line = kdeglobals.substr(0, kdeglobals.find('\n'));
        kdeglobals.remove_prefix(std::min(kdeglobals.size(), line.size() + 1));
        if (line.starts_with('['))
        {
            isGeneral = line.starts_with("[General]") && line.find_first_not_of(" \r", 9) == std::string_view::npos;
        }
        else if (isGeneral && line.starts_with("font="))
        {
            std::string_view name = line.substr(5);
            name = name.substr(0, name.find_first_of(",\r"));
            if (!name.empty())
            {
                return std::string(name);
            }
        }
    }
    return "Noto Sans";
}

} // namespace osmium::editor
