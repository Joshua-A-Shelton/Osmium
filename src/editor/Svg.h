#pragma once

// Reads and draws the small part of SVG that KDE uses when it exports the
// buttons of the desktop's window decoration (spec §10.5): groups, paths of
// lines and curves, polygons, rectangles, circles, plain colors, and linear
// and radial gradients.
//
// Anything else that would show, such as text, is an error rather than left
// out: then the picture wouldn't be the right one.

#include "core/Error.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

class Svg
{
public:
    static Result<Svg> read(std::string_view text);

    // The size it's meant to be shown at, if the file tells. KDE stretches
    // every button to a square of 50 by 50, and the stretching is still in
    // the file: a 46 by 32 button is scaled by 50/46 and 50/32. 0 if there's
    // no such scaling.
    float naturalWidth() const
    {
        return natural[0];
    }
    float naturalHeight() const
    {
        return natural[1];
    }

    // Drawn to fill width x height pixels, stretching it if it has to. Four
    // bytes per pixel: red, green, blue (not multiplied by the opacity) and
    // opacity; rows from the top.
    std::vector<uint8_t> draw(uint32_t width, uint32_t height) const;

private:
    friend class SvgReader;
    friend class SvgPainter;

    struct Point
    {
        double x = 0;
        double y = 0;
    };
    // x' = a x + c y + e, y' = b x + d y + f
    struct Matrix
    {
        double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
        Point operator()(Point p) const
        {
            return {a * p.x + c * p.y + e, b * p.x + d * p.y + f};
        }
        Matrix operator*(const Matrix& inner) const; // inner first
        Matrix inverse() const;                      // of one that can be inverted
    };
    struct Color
    {
        double r = 0, g = 0, b = 0, a = 1;
    };
    struct Gradient
    {
        struct Stop
        {
            double offset = 0;
            Color color;
        };
        bool radial = false;
        bool inBounds = true;            // coordinates are 0 to 1 across the shape's bounds
        std::array<double, 5> place = {}; // x1 y1 x2 y2, or cx cy r fx fy
        std::vector<Stop> stops;         // in order, at least one
    };
    struct Paint
    {
        bool shown = false;
        Color color;          // its opacity counts for a gradient too
        std::string gradient; // its name; empty for a plain color
    };
    enum class Cap
    {
        Butt,
        Round,
        Square,
    };
    enum class Join
    {
        Miter,
        Round,
        Bevel,
    };
    struct Style
    {
        Matrix matrix;
        double opacity = 1;
        Paint fill = {.shown = true, .color = {}, .gradient = {}};
        Paint stroke;
        bool evenOdd = false;
        double strokeWidth = 1;
        double miterLimit = 4;
        Cap cap = Cap::Butt;
        Join join = Join::Miter;
        bool fixedWidth = false; // the stroke's width is in pixels, whatever the scale
    };
    struct Contour
    {
        std::vector<Point> points; // curves have been cut into lines
        bool closed = false;
    };
    struct Shape
    {
        Style style;
        std::vector<Contour> contours;
    };

    std::array<double, 4> viewBox = {}; // x, y, width, height
    std::array<float, 2> natural = {};
    std::map<std::string, Gradient, std::less<>> gradients;
    std::vector<Shape> shapes; // in drawing order
};

} // namespace osmium::editor
