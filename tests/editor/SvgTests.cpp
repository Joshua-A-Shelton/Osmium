#define DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
#include <doctest/doctest.h>

#include "editor/Svg.h"

#include <array>
#include <string>

using namespace osmium;
using namespace osmium::editor;

namespace {

using Pixel = std::array<int, 4>;

std::string svg(const std::string& inside, const std::string& size = "10 10")
{
    return "<?xml version=\"1.0\"?>\n<!-- a > comment -->\n<svg viewBox=\"0 0 " + size +
           "\" xmlns='x'>\n<title>A &lt; b</title>\n" + inside + "</svg>\n";
}

struct Picture
{
    uint32_t width;
    std::vector<uint8_t> bytes;
    Pixel at(uint32_t x, uint32_t y) const
    {
        size_t i = (size_t{y} * width + x) * 4;
        return {bytes[i], bytes[i + 1], bytes[i + 2], bytes[i + 3]};
    }
    int opacity(uint32_t x, uint32_t y) const
    {
        return at(x, y)[3];
    }
};

Picture drawn(const std::string& text, uint32_t width = 10, uint32_t height = 10)
{
    Result<Svg> read = Svg::read(text);
    INFO((read ? "" : read.error().message));
    REQUIRE(read);
    Picture picture = {width, read->draw(width, height)};
    REQUIRE(picture.bytes.size() == size_t{width} * height * 4);
    return picture;
}

bool near(int a, int b, int by = 2)
{
    return a - b <= by && b - a <= by;
}

} // namespace

TEST_CASE("svg: shapes, colors and opacity")
{
    Picture p = drawn(svg(R"x(<g fill="#ff8000" opacity="0.5"><g fill-opacity="0.5">
        <rect x="1" y="1" width="4" height="4.5"/></g><path fill="none" d="M0,0 L10,0 L10,10 Z"/></g>
        <circle cx="8" cy="8" r="2" fill="white"/>)x"));
    CHECK(p.opacity(0, 0) == 0);
    CHECK(p.at(2, 2) == Pixel{255, 128, 0, 64});
    CHECK(near(p.opacity(2, 5), 32)); // half covered
    CHECK(p.at(7, 7) == Pixel{255, 255, 255, 255});
    CHECK(p.opacity(9, 9) > 40);
    CHECK(p.opacity(9, 9) < 200);
    // What's on top covers what's below by its opacity.
    p = drawn(svg(R"x(<rect x="0" y="0" width="10" height="10" fill="#ff0000"/>
        <rect x="0" y="0" width="10" height="10" fill="#0000ff" opacity="0.25"/>)x"));
    CHECK(near(p.at(5, 5)[0], 191));
    CHECK(near(p.at(5, 5)[2], 64));
    CHECK(p.opacity(5, 5) == 255);
}

TEST_CASE("svg: inside is by the fill rule")
{
    std::string twice = "d=\"M0,0 L10,0 L10,10 L0,10 Z M2,2 L8,2 L8,8 L2,8 Z\"/>";
    CHECK(drawn(svg("<path fill-rule=\"nonzero\" " + twice)).opacity(5, 5) == 255);
    Picture hole = drawn(svg("<path fill-rule=\"evenodd\" " + twice));
    CHECK(hole.opacity(5, 5) == 0);
    CHECK(hole.opacity(1, 5) == 255);
}

TEST_CASE("svg: lines, their ends and corners")
{
    auto line = [](const std::string& attributes, const std::string& path) {
        return drawn(svg("<path fill=\"none\" stroke=\"black\" stroke-width=\"2\" " + attributes + " d=\"" + path + "\"/>"));
    };
    std::string across = "M3,5 L7,5";
    CHECK(line("", across).opacity(4, 4) == 255);
    CHECK(line("", across).opacity(4, 6) == 0);
    CHECK(line("", across).opacity(2, 4) == 0);
    CHECK(line("stroke-linecap=\"square\"", across).opacity(2, 4) == 255);
    int round = line("stroke-linecap=\"round\"", across).opacity(2, 4);
    CHECK(near(round, 200, 6)); // a quarter of a circle
    // Where pieces overlap, a line isn't any more opaque.
    CHECK(near(line("stroke-opacity=\"0.5\"", "M2,2 L8,8 M8,2 L2,8").opacity(4, 4), 128));

    std::string corner = "M2,8 L2,2 L8,2";
    CHECK(line("stroke-linejoin=\"miter\"", corner).opacity(1, 1) == 255);
    CHECK(near(line("stroke-linejoin=\"bevel\"", corner).opacity(1, 1), 128, 6));
    CHECK(near(line("stroke-linejoin=\"round\"", corner).opacity(1, 1), 200, 6));
    CHECK(near(line("stroke-linejoin=\"miter\" stroke-miterlimit=\"1\"", corner).opacity(1, 1), 128, 6));
    CHECK(line("", "M2,2 L8,2 L8,8 L2,8 Z").opacity(1, 1) == 255); // closed: corners all around

    // The same as lists of points.
    std::string points = " fill=\"none\" stroke=\"black\" stroke-width=\"2\" points=\"2,8 2,2 8,2 \"/>";
    Picture open = drawn(svg("<polyline" + points));
    CHECK(open.opacity(1, 1) == 255);
    CHECK(open.opacity(5, 5) == 0);
    CHECK(near(drawn(svg("<polygon" + points)).opacity(4, 5), 255));

    // Scaled, a line gets wider, unless it says it doesn't.
    std::string scaled = "transform=\"matrix(2,0,0,2,0,0)\"";
    CHECK(line(scaled, "M0,2.5 L5,2.5").opacity(5, 3) == 255);
    CHECK(line(scaled + " vector-effect=\"non-scaling-stroke\"", "M0,2.5 L5,2.5").opacity(5, 3) == 0);
    CHECK(line(scaled + " vector-effect=\"non-scaling-stroke\"", "M0,2.5 L5,2.5").opacity(5, 4) == 255);
}

TEST_CASE("svg: curves")
{
    // A quarter of a circle.
    Picture p = drawn(svg("<path d=\"M0,0 L10,0 C10,5.523 5.523,10 0,10 Z\"/>"));
    CHECK(p.opacity(6, 6) == 255);
    CHECK(p.opacity(8, 8) == 0);
    double area = 0;
    for (size_t i = 3; i < p.bytes.size(); i += 4)
    {
        area += p.bytes[i] / 255.0;
    }
    CHECK(area == doctest::Approx(78.5).epsilon(0.01));
}

TEST_CASE("svg: gradients")
{
    std::string defs = R"x(<defs>
        <linearGradient gradientUnits="objectBoundingBox" x1="0" y1="0" x2="1" y2="0" id="a">
          <stop offset="0" stop-color="#000000"/><stop offset="0.5" stop-color="#ffffff"/>
          <stop offset="1" stop-color="#ffffff" stop-opacity="0"/></linearGradient>
        <radialGradient gradientUnits="userSpaceOnUse" cx="50" cy="50" r="50" fx="50" fy="50" id="b">
          <stop offset="0" stop-color="#ffffff"/><stop offset="1" stop-color="#000000"/></radialGradient></defs>)x";
    Picture a = drawn(svg(defs + R"x(<rect x="0" y="0" width="100" height="100" fill="url(#a)"/>)x", "100 100"), 100, 100);
    CHECK(near(a.at(25, 50)[0], 130));
    CHECK(near(a.at(75, 50)[3], 125));
    CHECK(near(a.at(75, 50)[0], 255));
    Picture b = drawn(svg(defs + R"x(<rect x="0" y="0" width="100" height="100" fill="url(#b)"/>)x", "100 100"), 100, 100);
    CHECK(near(b.at(50, 50)[0], 253, 3));
    CHECK(near(b.at(75, 50)[0], 125, 3));
    CHECK(b.at(0, 0)[0] == 0);
}

TEST_CASE("svg: a button as KDE exports it, and its real size")
{
    std::string button = svg(R"x(<g fill="none" stroke="black" stroke-width="1" fill-rule="evenodd">
        <g transform="matrix(1,0,0,1,0,0)" font-family="Noto Sans" font-size="10"></g>
        <g fill="#000000" transform="matrix(1.08696,0,0,1.5625,0,0)" opacity="0"><rect x="0" y="0" width="46" height="32"/></g>
        <g stroke="#ff6a1a" stroke-width="2" stroke-linecap="round" transform="matrix(1.08696,0,0,1.5625,0,0)">
        <path vector-effect="none" fill-rule="nonzero" d="M18,11 L28,21 M28,11 L18,21 "/></g></g>)x",
                             "50 50");
    Result<Svg> read = Svg::read(button);
    REQUIRE(read);
    CHECK(read->naturalWidth() == doctest::Approx(46).epsilon(0.001));
    CHECK(read->naturalHeight() == doctest::Approx(32).epsilon(0.001));
    Picture p = {46, read->draw(46, 32)};
    CHECK(near(p.at(22, 15)[0], 255));
    CHECK(near(p.at(22, 15)[1], 0x6A));
    CHECK(p.opacity(22, 15) > 240);
    CHECK(p.opacity(5, 5) == 0);
    CHECK(Svg::read(svg(""))->naturalWidth() == 0);
}

TEST_CASE("svg: what isn't supported or is broken is an error")
{
    for (const char* inside : {
             "<text>x</text>",
             "<image/>",
             "<path d=\"M0,0 A1,1 0 0 0 1,1\"/>",
             "<path d=\"M0,0 L1\"/>",
             "<path d=\"L1,1\"/>",
             "<path d=\"Z\"/>",
             "<path d=\"M0,0 L1,1 Z 3,3\"/>",
             "<path d=\"M0,0 L1e30,1\"/>",
             "<path d=\"M0,0 Lnan,1\"/>",
             "<polyline points=\"1,2 3\"/>",
             "<rect fill=\"red\"/>",
             "<rect fill=\"url(#none)\"/>",
             "<rect x=\"1cm\"/>",
             "<rect style=\"fill:none\"/>",
             "<g transform=\"rotate(3)\"/><rect transform=\"rotate(3)\"/>",
             "<rect transform=\"matrix(0,0,0,0,0,0)\"/>",
             "<linearGradient id=\"a\"/>",
             "<rect x=1/>",
             "<rect x=\"1",
             "<rect x",
         })
    {
        INFO(inside);
        CHECK(!Svg::read(svg(inside)));
    }
    CHECK(!Svg::read(""));
    CHECK(!Svg::read("<svg viewBox=\"0 0 0 5\"></svg>"));
    CHECK(!Svg::read("<svg/>"));
    CHECK(Svg::read(svg("</g></g><stop/><g/>"))); // odd, but harmless
}
