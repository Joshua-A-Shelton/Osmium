#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/DesktopTheme.h"

#include <algorithm>
#include <cmath>
#include <string>

using namespace osmium::editor;
using osmium::render::Color;

namespace {

double contrast(Color a, Color b)
{
    auto luminance = [](Color c) {
        auto linear = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b);
    };
    double light = std::max(luminance(a), luminance(b));
    double dark = std::min(luminance(a), luminance(b));
    return (light + 0.05) / (dark + 0.05);
}

void checkReadable(const Theme& t)
{
    for (Color behind : {t.background, t.panel, t.popup, t.hover, t.selection, t.match})
    {
        INFO(colorText(behind));
        CHECK(contrast(t.text, behind) >= 4);
    }
    for (Color part : {t.comment, t.keyword, t.type, t.function, t.string, t.escape, t.number, t.directive})
    {
        INFO(colorText(part));
        CHECK(contrast(part, t.background) >= 4.5);
    }
    for (Color behind : {t.background, t.panel, t.popup})
    {
        INFO(colorText(behind));
        CHECK(contrast(t.mutedText, behind) >= 4);
        CHECK(contrast(t.accent, behind) >= 4);
        CHECK(contrast(t.error, behind) >= 4);
        CHECK(contrast(t.faintText, behind) >= 3);
    }
}

const std::string dark = R"([ColorEffects:Disabled]
Color=1,2,3

[Colors:Header][Inactive]
BackgroundNormal=1,1,1

[Colors:Selection]
BackgroundNormal=194,90,36

[Colors:View]
BackgroundAlternate=17,16,15
BackgroundNormal=11,11,10
DecorationFocus=255,122,34
ForegroundInactive=165,156,151
ForegroundNegative=232,67,42
ForegroundNeutral=255,194,61
ForegroundNormal=234,228,225

[Colors:Window]
BackgroundNormal=21,20,19

[General]
ColorScheme=Test

[WM]
activeBackground=34,28,25
activeForeground=242,230,220
inactiveBackground=27,25,24
inactiveForeground=165,156,151
)";

} // namespace

TEST_CASE("desktop theme: KDE's colors")
{
    std::optional<Theme> theme = readColorScheme(dark);
    REQUIRE(theme);
    CHECK(colorText(theme->background) == "#0B0B0A");
    CHECK(colorText(theme->gutter) == "#11100F");
    CHECK(colorText(theme->panel) == "#151413");
    CHECK(colorText(theme->text) == "#EAE4E1");
    CHECK(colorText(theme->mutedText) == "#A59C97");
    CHECK(colorText(theme->accent) == "#FF7A22");
    CHECK(colorText(theme->titleBar) == "#221C19");
    CHECK(colorText(theme->titleText) == "#F2E6DC");
    CHECK(colorText(theme->inactiveTitleBar) == "#1B1918");
    checkReadable(*theme);
}

TEST_CASE("desktop theme: colors that don't go together are made readable")
{
    // Breeze's light accent is too pale for text, and dark windows with light
    // text fields need two text colors.
    std::optional<Theme> theme = readColorScheme("[Colors:View]\r\nBackgroundNormal=#FFFFFF\r\n"
                                                 "ForegroundNormal[$i]=35, 38, 41\r\nDecorationFocus=61,174,233\r\n"
                                                 "BackgroundAlternate=30,30,30\r\nForegroundInactive=220,220,220\r\n"
                                                 "[Colors:Window]\r\nBackgroundNormal=40,40,40\r\n"
                                                 "[Colors:Selection]\r\nBackgroundNormal=10,20,60\r\n"
                                                 "[WM]\r\nactiveBackground=40,40,40\r\n");
    REQUIRE(theme);
    CHECK(colorText(theme->background) == "#FFFFFF");
    CHECK(theme->panel.r > 0.8f);
    CHECK(colorText(theme->titleBar) == colorText(theme->panel)); // a color without its text's is no use
    checkReadable(*theme);
}

TEST_CASE("desktop theme: none without a color scheme")
{
    CHECK(!readColorScheme(""));
    CHECK(!readColorScheme("[General]\nColorScheme=BreezeDark\n"));
    CHECK(!readColorScheme("[Colors:View]\nBackgroundNormal=1,2\nForegroundNormal=255,255,255\n"));
    CHECK(!readColorScheme("[Colors:View]\nBackgroundNormal=1,2,300\nForegroundNormal=255,255,255\n"));
    CHECK(!readColorScheme("[Colors:View]\nBackgroundNormal=1,2,3\nForegroundNormal=9,9,9\n")); // can't be read
}
