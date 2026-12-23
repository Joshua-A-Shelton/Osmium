#pragma once

// The two fonts text is drawn in, as the settings name them (spec §4.1):
// one for files' text, and one for menus, tabs and panels. The bundled font
// stands in for one that can't be had, and for the characters they lack.

#include "editor/Settings.h"
#include "text/Font.h"
#include "text/Typeface.h"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

class Fonts
{
public:
    static constexpr std::string_view bundledName = "JetBrains Mono";

    // `folders` is where the system's fonts are.
    Fonts(text::Font bundledFont, std::vector<std::filesystem::path> folders);

    // Loads what the settings call for, if it's something else than now.
    // `desktopFonts` are what "system" stands for: the first that's there.
    // Returns messages about fonts that can't be used. `isNew` tells whether
    // the typefaces are others now; the ones from before are gone then.
    std::vector<std::string> load(const Settings& settings, std::span<const std::string> desktopFonts, bool& isNew);

    text::Typeface textFace() const
    {
        return faceOf(forText);
    }
    text::Typeface interfaceFace() const
    {
        return faceOf(forInterface);
    }

private:
    struct Choice
    {
        std::vector<std::string> names; // that were looked for
        std::unique_ptr<text::Font> font; // null for the bundled one
    };
    text::Typeface faceOf(const Choice& choice) const;
    // The first of the names that can be used; if it's none, says why.
    std::unique_ptr<text::Font> find(std::span<const std::string> names, bool monospace, std::string& problem) const;

    text::Font bundled;
    std::vector<std::filesystem::path> folders;
    Choice forText;
    Choice forInterface;
};

// The interface's font in KDE's settings, or its default if they have none.
// From the contents of the file "kdeglobals".
std::string readDesktopFont(std::string_view kdeglobals);

} // namespace osmium::editor
