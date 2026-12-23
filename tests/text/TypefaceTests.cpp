// Typefaces, and finding fonts by their names. The only font there is here is
// the bundled one, so others are made of it.

#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "core/File.h"
#include "editor/Fonts.h"
#include "text/FontFinder.h"
#include "text/Typeface.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace osmium;
using namespace osmium::text;

namespace {

const std::filesystem::path bundledPath = OSMIUM_ASSETS_DIR "/fonts/JetBrainsMono-Regular.ttf";

std::vector<std::byte> bundledBytes()
{
    Result<std::vector<std::byte>> bytes = readFile(bundledPath);
    REQUIRE(bytes);
    return std::move(*bytes);
}

size_t tableAt(const std::vector<std::byte>& font, std::string_view tag)
{
    auto byte = [&](size_t i) { return static_cast<size_t>(font[i]); };
    for (size_t entry = 12;; entry += 16)
    {
        if (std::ranges::equal(tag, std::span(font).subspan(entry, 4), {}, [](char c) { return std::byte(c); }))
        {
            return byte(entry + 8) << 24 | byte(entry + 9) << 16 | byte(entry + 10) << 8 | byte(entry + 11);
        }
    }
}

// Called "JetBrainz Mono", with a W that's 1200 units wide instead of 600.
std::vector<std::byte> madeFont()
{
    std::vector<std::byte> bytes = bundledBytes();
    Result<Font> font = Font::load(bytes);
    REQUIRE(font);
    size_t advance = tableAt(bytes, "hmtx") + size_t{4} * font->glyphFor(U'W');
    bytes[advance] = std::byte(1200 >> 8);
    bytes[advance + 1] = std::byte(1200 & 0xFF);
    constexpr std::string_view name("\0B\0r\0a\0i\0n\0s", 12);
    auto isByte = [](std::byte b, char c) { return b == std::byte(c); };
    for (auto at = bytes.begin();; ++at)
    {
        at = std::search(at, bytes.end(), name.begin(), name.end(), isByte);
        if (at == bytes.end())
        {
            return bytes;
        }
        at[11] = std::byte('z');
    }
}

struct FontFolder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "osmium-font-test";
    FontFolder()
    {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path / "deeper");
    }
    ~FontFolder()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
    void write(const char* name, const std::vector<std::byte>& bytes) const
    {
        std::string_view pieces[] = {{reinterpret_cast<const char*>(bytes.data()), bytes.size()}};
        REQUIRE(writeFile(path / name, pieces));
    }
};

} // namespace

TEST_CASE("typeface: widths of characters that follow each other")
{
    Result<Font> mono = Font::loadFile(bundledPath);
    Result<Font> wide = Font::load(madeFont());
    REQUIRE(mono);
    REQUIRE(wide);
    CHECK(Typeface(*mono).isMonospace());
    Typeface typeface(*wide, &*mono);
    CHECK(!typeface.isMonospace());
    CHECK(typeface.width("") == 0.0f);
    CHECK(typeface.width("aWa") == doctest::Approx(2.4f));
    CHECK(typeface.width("\t\xE2\x86\x92") == doctest::Approx(3.0f)); // a tab, and an arrow
    CHECK(typeface.offsetAt("aWa", -1) == 0);
    CHECK(typeface.offsetAt("aWa", 0.4f) == 1);
    CHECK(typeface.offsetAt("aWa", 1.1f) == 1); // in the W's left half
    CHECK(typeface.offsetAt("aWa", 1.3f) == 2);
    CHECK(typeface.offsetAt("aWa", 9) == 3);
    CHECK(typeface.offsetAt("\xE2\x86\x92", 0.5f) == 3); // never inside a character
    CHECK(!typeface.faceFor(U'a').isFallback);
    CHECK(!typeface.faceFor(U'\U0010FFFF').isFallback); // neither has it
}

TEST_CASE("font finder: by the family's name or the full one")
{
    FontFolder folder;
    folder.write("deeper/JetBrainsMono-Regular.ttf", bundledBytes());
    folder.write("something.ttf", madeFont());
    folder.write("broken.ttf", std::vector<std::byte>(100));
    std::vector<std::filesystem::path> folders = {folder.path / "missing", folder.path};

    Result<FontNames> names = readFontNames(folder.path / "deeper" / "JetBrainsMono-Regular.ttf");
    REQUIRE(names);
    CHECK(std::ranges::contains(names->families, "JetBrains Mono"));
    CHECK(names->weight == 400);
    CHECK(!names->isItalic);
    CHECK(names->hasOutlines);
    CHECK(!readFontNames(folder.path / "broken.ttf"));

    CHECK(findFont(folders, "jetbrains mono") == folder.path / "deeper" / "JetBrainsMono-Regular.ttf");
    CHECK(findFont(folders, names->fullName) == folder.path / "deeper" / "JetBrainsMono-Regular.ttf");
    CHECK(findFont(folders, "JetBrainz Mono") == folder.path / "something.ttf"); // whatever the file is called
    CHECK(!findFont(folders, "JetBrains"));
    CHECK(!findFont(folders, ""));
}

TEST_CASE("fonts: what the settings call for, or the bundled one")
{
    using editor::Fonts;
    FontFolder folder;
    folder.write("a.ttf", madeFont());
    Result<Font> bundled = Font::loadFile(bundledPath);
    REQUIRE(bundled);
    Fonts fonts(std::move(*bundled), {folder.path});
    editor::Settings settings;
    std::vector<std::string> desktop = {"Missing", "JetBrainz Mono"};
    bool isNew = false;
    CHECK(fonts.load(settings, desktop, isNew).empty());
    CHECK(isNew);
    CHECK(fonts.textFace().isMonospace());
    CHECK(!fonts.interfaceFace().isMonospace()); // the desktop's second choice
    CHECK(fonts.load(settings, desktop, isNew).empty());
    CHECK(!isNew);

    desktop = {"Missing"}; // that's nobody's mistake
    CHECK(fonts.load(settings, desktop, isNew).empty());
    CHECK(isNew);
    CHECK(fonts.interfaceFace().isMonospace());

    settings.font = "JetBrainz Mono"; // not monospace
    settings.interfaceFont = "Nothing";
    CHECK(fonts.load(settings, desktop, isNew).size() == 2);
    CHECK(fonts.textFace().isMonospace());
}

TEST_CASE("fonts: KDE's choice for the interface")
{
    using editor::readDesktopFont;
    CHECK(readDesktopFont("") == "Noto Sans");
    CHECK(readDesktopFont("[General]\nfixed=Hack,10\nfont=Fira Sans,10,-1,5,50,0,0,0,0,0\n") == "Fira Sans");
    CHECK(readDesktopFont("[WM]\nfont=Other,9\n[General]\r\nfont=Inter\r\n") == "Inter");
    CHECK(readDesktopFont("[WM]\nfont=Other,9\n") == "Noto Sans");
}
