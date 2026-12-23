#include "editor/Svg.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <utility>

namespace osmium::editor {

namespace {

constexpr int curveSteps = 16;  // lines per curve: enough for something as small as a button
constexpr int circleSteps = 64; // the same for a whole circle
constexpr int rowSamples = 16;  // lines per row of pixels on which coverage is measured

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// Takes a number off the front of a list, with what separates it.
std::optional<double> takeNumber(std::string_view& text)
{
    while (!text.empty() && (isSpace(text.front()) || text.front() == ','))
    {
        text.remove_prefix(1);
    }
    double number = 0;
    std::from_chars_result read = std::from_chars(text.data(), text.data() + text.size(), number);
    if (read.ec != std::errc() || !std::isfinite(number) || std::abs(number) > 1e6)
    {
        return std::nullopt;
    }
    text.remove_prefix(static_cast<size_t>(read.ptr - text.data()));
    return number;
}

} // namespace

// --- Reading -----------------------------------------------------------------------

Svg::Matrix Svg::Matrix::operator*(const Matrix& m) const
{
    return {a * m.a + c * m.b,     b * m.a + d * m.b,     a * m.c + c * m.d,
            b * m.c + d * m.d,     a * m.e + c * m.f + e, b * m.e + d * m.f + f};
}

Svg::Matrix Svg::Matrix::inverse() const
{
    double det = a * d - b * c;
    return {d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det};
}

// Goes through the tags. The first problem is kept, and ends it.
class SvgReader
{
public:
    explicit SvgReader(std::string_view file) : rest(file)
    {
    }

    Result<Svg> read()
    {
        while (problem.empty() && nextTag())
        {
            handleTag();
        }
        if (problem.empty() && !(svg.viewBox[2] > 0 && svg.viewBox[3] > 0))
        {
            problem = "it has no size";
        }
        for (const Svg::Shape& shape : svg.shapes)
        {
            for (const Svg::Paint* paint : {&shape.style.fill, &shape.style.stroke})
            {
                if (paint->shown && !paint->gradient.empty() && !svg.gradients.contains(paint->gradient))
                {
                    problem = std::format("there's no gradient \"{}\"", paint->gradient);
                }
            }
        }
        for (const auto& [id, made] : svg.gradients)
        {
            if (made.stops.empty())
            {
                problem = std::format("the gradient \"{}\" has no colors", id);
            }
        }
        if (!problem.empty())
        {
            return fail(ErrorCode::InvalidData, "can't draw this SVG: " + problem);
        }
        return std::move(svg);
    }

private:
    // The next tag, into `name` and the rest; false at the end. Text between
    // tags, comments and declarations are skipped.
    bool nextTag()
    {
        while (true)
        {
            size_t start = rest.find('<');
            if (start == std::string_view::npos)
            {
                return false;
            }
            rest.remove_prefix(start);
            std::string_view end = rest.starts_with("<!--") ? "-->" : ">";
            bool skipped = rest.starts_with("<!") || rest.starts_with("<?");
            if (!skipped)
            {
                break;
            }
            size_t at = rest.find(end);
            rest.remove_prefix(at == std::string_view::npos ? rest.size() : at + end.size());
        }
        rest.remove_prefix(1);
        closing = rest.starts_with('/');
        rest.remove_prefix(closing ? 1 : 0);
        name = takeName();
        attributes.clear();
        while (true)
        {
            skipSpace();
            empty = rest.starts_with("/>");
            if (empty || rest.starts_with('>'))
            {
                rest.remove_prefix(empty ? 2 : 1);
                return true;
            }
            std::string_view key = takeName();
            skipSpace();
            bool hasValue = !key.empty() && rest.starts_with('=');
            rest.remove_prefix(hasValue ? 1 : 0);
            skipSpace();
            char quote = rest.empty() ? '\0' : rest.front();
            size_t end = quote == '"' || quote == '\'' ? rest.find(quote, 1) : std::string_view::npos;
            if (!hasValue || end == std::string_view::npos)
            {
                problem = std::format("the tag <{}> is broken", name);
                return false;
            }
            attributes.emplace_back(key, rest.substr(1, end - 1));
            rest.remove_prefix(end + 1);
        }
    }

    void skipSpace()
    {
        while (!rest.empty() && isSpace(rest.front()))
        {
            rest.remove_prefix(1);
        }
    }

    std::string_view takeName()
    {
        size_t length = 0;
        while (length < rest.size() && !isSpace(rest[length]) &&
               std::string_view("=/><\"'").find(rest[length]) == std::string_view::npos)
        {
            ++length;
        }
        std::string_view taken = rest.substr(0, length);
        rest.remove_prefix(length);
        return taken;
    }

    std::optional<std::string_view> attribute(std::string_view key) const
    {
        auto found = std::ranges::find(attributes, key, &std::pair<std::string_view, std::string_view>::first);
        return found == attributes.end() ? std::nullopt : std::optional(found->second);
    }

    // A number, or `otherwise` if it isn't given.
    double number(std::string_view key, double otherwise)
    {
        std::optional<std::string_view> text = attribute(key);
        if (!text)
        {
            return otherwise;
        }
        std::string_view left = *text;
        std::optional<double> value = takeNumber(left);
        if (!value || !left.empty())
        {
            problem = std::format("{}=\"{}\" isn't supported", key, *text);
            return otherwise;
        }
        return *value;
    }

    std::optional<Svg::Color> color(std::string_view text)
    {
        if (text == "black" || text == "white")
        {
            double value = text == "white" ? 1 : 0;
            return Svg::Color{value, value, value, 1};
        }
        uint32_t rgb = 0;
        const char* end = text.data() + text.size();
        if (text.size() != 7 || text[0] != '#' || std::from_chars(text.data() + 1, end, rgb, 16).ptr != end)
        {
            problem = std::format("the color \"{}\" isn't supported", text);
            return std::nullopt;
        }
        return Svg::Color{(rgb >> 16) / 255.0, (rgb >> 8 & 0xFF) / 255.0, (rgb & 0xFF) / 255.0, 1};
    }

    void readPaint(std::string_view key, Svg::Paint& paint)
    {
        if (std::optional<std::string_view> text = attribute(key))
        {
            paint.shown = *text != "none";
            paint.gradient.clear();
            if (text->starts_with("url(#") && text->ends_with(')'))
            {
                paint.gradient = text->substr(5, text->size() - 6);
                paint.color = {.a = paint.color.a};
            }
            else if (paint.shown)
            {
                double opacity = paint.color.a;
                paint.color = color(*text).value_or(Svg::Color{});
                paint.color.a = opacity;
            }
        }
        paint.color.a = std::clamp(number(std::string(key) + "-opacity", paint.color.a), 0.0, 1.0);
    }

    template <class T>
    void readChoice(std::string_view key, T& choice,
                    std::initializer_list<std::pair<std::string_view, T>> known)
    {
        if (std::optional<std::string_view> text = attribute(key))
        {
            auto found = std::ranges::find(known, *text, &std::pair<std::string_view, T>::first);
            if (found == known.end())
            {
                problem = std::format("{}=\"{}\" isn't supported", key, *text);
                return;
            }
            choice = found->second;
        }
    }

    // What this tag has, on top of what's around it.
    Svg::Style readStyle()
    {
        Svg::Style style = groups.empty() ? Svg::Style{} : groups.back();
        readPaint("fill", style.fill);
        readPaint("stroke", style.stroke);
        style.opacity *= std::clamp(number("opacity", 1), 0.0, 1.0);
        style.strokeWidth = number("stroke-width", style.strokeWidth);
        style.miterLimit = number("stroke-miterlimit", style.miterLimit);
        readChoice<bool>("fill-rule", style.evenOdd, {{"nonzero", false}, {"evenodd", true}});
        readChoice<bool>("vector-effect", style.fixedWidth, {{"none", false}, {"non-scaling-stroke", true}});
        readChoice<Svg::Cap>("stroke-linecap", style.cap,
                             {{"butt", Svg::Cap::Butt}, {"round", Svg::Cap::Round}, {"square", Svg::Cap::Square}});
        readChoice<Svg::Join>("stroke-linejoin", style.join,
                              {{"miter", Svg::Join::Miter}, {"round", Svg::Join::Round}, {"bevel", Svg::Join::Bevel}});
        for (std::string_view key : {"style", "stroke-dasharray", "clip-path", "mask", "filter"})
        {
            if (attribute(key))
            {
                problem = std::format("\"{}\" isn't supported", key);
            }
        }
        if (std::optional<std::string_view> text = attribute("transform"))
        {
            std::string_view left = *text;
            std::array<double, 6> m = {};
            bool good = left.starts_with("matrix(") && left.ends_with(')');
            left = good ? left.substr(7, left.size() - 8) : left;
            for (double& value : m)
            {
                std::optional<double> read = good ? takeNumber(left) : std::nullopt;
                good = read.has_value();
                value = read.value_or(0);
            }
            if (!good || !left.empty() || std::abs(m[0] * m[3] - m[1] * m[2]) < 1e-9)
            {
                problem = std::format("the transform \"{}\" isn't supported", *text);
                return style;
            }
            Svg::Matrix own = {m[0], m[1], m[2], m[3], m[4], m[5]};
            // The first one that scales is KDE's stretching to a square.
            if (svg.natural[0] == 0 && own.b == 0 && own.c == 0 && own.a > 0 && own.d > 0 &&
                (own.a != 1 || own.d != 1))
            {
                svg.natural = {static_cast<float>(svg.viewBox[2] / own.a), static_cast<float>(svg.viewBox[3] / own.d)};
            }
            style.matrix = style.matrix * own;
        }
        return style;
    }

    // "M18,11 L28,21 C... Z", which is how Qt writes every path.
    std::vector<Svg::Contour> readPath(std::string_view text)
    {
        std::string_view left = text;
        std::vector<Svg::Contour> contours;
        char command = 0;
        auto bad = [&] {
            problem = std::format("the path \"{}\" isn't supported", text.substr(0, 40));
            return std::vector<Svg::Contour>();
        };
        while (true)
        {
            while (!left.empty() && (isSpace(left.front()) || left.front() == ','))
            {
                left.remove_prefix(1);
            }
            if (left.empty())
            {
                return contours;
            }
            if (std::string_view("MLCZ").find(left.front()) != std::string_view::npos)
            {
                command = left.front();
                left.remove_prefix(1);
                if (command == 'Z')
                {
                    if (contours.empty())
                    {
                        return bad();
                    }
                    contours.back().closed = true;
                    continue;
                }
            }
            else if (command == 0 || command == 'Z')
            {
                return bad();
            }
            std::array<Svg::Point, 3> points;
            size_t count = command == 'C' ? 3 : 1;
            for (size_t i = 0; i < count; ++i)
            {
                std::optional<double> x = takeNumber(left);
                std::optional<double> y = x ? takeNumber(left) : std::nullopt;
                if (!y)
                {
                    return bad();
                }
                points[i] = {*x, *y};
            }
            if (command == 'M')
            {
                contours.push_back({{points[0]}, false});
                command = 'L'; // for any more points
                continue;
            }
            if (contours.empty())
            {
                return bad();
            }
            if (contours.back().closed) // it goes on where that one began
            {
                contours.push_back({{contours.back().points.front()}, false});
            }
            std::vector<Svg::Point>& line = contours.back().points;
            if (command == 'L')
            {
                line.push_back(points[0]);
                continue;
            }
            Svg::Point from = line.back();
            for (int i = 1; i <= curveSteps; ++i)
            {
                double t = static_cast<double>(i) / curveSteps;
                double u = 1 - t;
                auto at = [&](double Svg::Point::* axis) {
                    return u * u * u * from.*axis + 3 * u * u * t * points[0].*axis +
                           3 * u * t * t * points[1].*axis + t * t * t * points[2].*axis;
                };
                line.push_back({at(&Svg::Point::x), at(&Svg::Point::y)});
            }
        }
    }

    void addShape(std::vector<Svg::Contour> contours)
    {
        Svg::Style style = readStyle();
        if (style.opacity > 0 && (style.fill.shown || style.stroke.shown))
        {
            svg.shapes.push_back({std::move(style), std::move(contours)});
        }
    }

    void addPoints(std::string_view text, bool closed)
    {
        std::string_view left = text;
        Svg::Contour contour = {{}, closed};
        while (left.find_first_not_of(" \t\r\n,") != std::string_view::npos)
        {
            std::optional<double> x = takeNumber(left);
            std::optional<double> y = x ? takeNumber(left) : std::nullopt;
            if (!y)
            {
                problem = std::format("the points \"{}\" aren't supported", text.substr(0, 40));
                return;
            }
            contour.points.push_back({*x, *y});
        }
        addShape({std::move(contour)});
    }

    void addEllipse(double rx, double ry)
    {
        Svg::Contour contour = {{}, true};
        double cx = number("cx", 0);
        double cy = number("cy", 0);
        for (int i = 0; i < circleSteps; ++i)
        {
            double angle = 2 * std::numbers::pi * i / circleSteps;
            contour.points.push_back({cx + rx * std::cos(angle), cy + ry * std::sin(angle)});
        }
        addShape({std::move(contour)});
    }

    void readGradient(bool radial)
    {
        Svg::Gradient made;
        made.radial = radial;
        readChoice<bool>("gradientUnits", made.inBounds, {{"objectBoundingBox", true}, {"userSpaceOnUse", false}});
        bool pad = true;
        readChoice<bool>("spreadMethod", pad, {{"pad", true}});
        if (attribute("gradientTransform"))
        {
            problem = "\"gradientTransform\" isn't supported";
        }
        if (radial)
        {
            double cx = number("cx", 0.5);
            double cy = number("cy", 0.5);
            made.place = {cx, cy, number("r", 0.5), number("fx", cx), number("fy", cy)};
        }
        else
        {
            made.place = {number("x1", 0), number("y1", 0), number("x2", 1), number("y2", 0), 0};
        }
        gradient = &(svg.gradients[std::string(attribute("id").value_or(""))] = std::move(made));
    }

    void readStop()
    {
        if (!gradient)
        {
            return;
        }
        Svg::Gradient::Stop stop;
        stop.offset = std::clamp(number("offset", 0), 0.0, 1.0);
        stop.color = color(attribute("stop-color").value_or("black")).value_or(Svg::Color{});
        stop.color.a = std::clamp(number("stop-opacity", 1), 0.0, 1.0);
        if (!gradient->stops.empty()) // they may not go back
        {
            stop.offset = std::max(stop.offset, gradient->stops.back().offset);
        }
        gradient->stops.push_back(stop);
    }

    void handleTag()
    {
        if (closing)
        {
            if (name == "g" && !groups.empty())
            {
                groups.pop_back();
            }
            else if (name == "linearGradient" || name == "radialGradient")
            {
                gradient = nullptr;
            }
            else if (name == ignored)
            {
                ignored = {};
            }
        }
        else if (!ignored.empty())
        {
            // inside a title or description
        }
        else if (name == "svg")
        {
            std::string_view left = attribute("viewBox").value_or("");
            for (double& value : svg.viewBox)
            {
                value = takeNumber(left).value_or(0);
            }
        }
        else if (name == "title" || name == "desc" || name == "metadata")
        {
            ignored = empty ? std::string_view() : name;
        }
        else if (name == "g")
        {
            if (!empty)
            {
                groups.push_back(readStyle());
            }
        }
        else if (name == "linearGradient" || name == "radialGradient")
        {
            readGradient(name == "radialGradient");
        }
        else if (name == "stop")
        {
            readStop();
        }
        else if (name == "path")
        {
            addShape(readPath(attribute("d").value_or("")));
        }
        else if (name == "rect")
        {
            double x = number("x", 0);
            double y = number("y", 0);
            double right = x + number("width", 0);
            double bottom = y + number("height", 0);
            if (attribute("rx") || attribute("ry"))
            {
                problem = "round corners aren't supported";
            }
            addShape({{{{x, y}, {right, y}, {right, bottom}, {x, bottom}}, true}});
        }
        else if (name == "polyline" || name == "polygon")
        {
            addPoints(attribute("points").value_or(""), name == "polygon");
        }
        else if (name == "circle")
        {
            double r = number("r", 0);
            addEllipse(r, r);
        }
        else if (name == "ellipse")
        {
            addEllipse(number("rx", 0), number("ry", 0));
        }
        else if (name != "defs")
        {
            problem = std::format("<{}> isn't supported", name);
        }
    }

    std::string_view rest; // what's still to be read
    Svg svg;
    std::string problem;
    // The current tag.
    std::string_view name;
    bool closing = false; // </g>
    bool empty = false;   // <g/>
    std::vector<std::pair<std::string_view, std::string_view>> attributes;

    std::vector<Svg::Style> groups; // the ones we're in
    Svg::Gradient* gradient = nullptr;
    std::string_view ignored; // the tag we're in, if what's in it doesn't show
};

Result<Svg> Svg::read(std::string_view text)
{
    return SvgReader(text).read();
}

// --- Drawing -----------------------------------------------------------------------

class SvgPainter
{
public:
    using Point = Svg::Point;
    using Polygon = std::vector<Point>;

    SvgPainter(const Svg& picture, uint32_t pixelWidth, uint32_t pixelHeight)
        : svg(picture), width(pixelWidth), height(pixelHeight),
          pixels(size_t{pixelWidth} * pixelHeight, Svg::Color{0, 0, 0, 0}),
          coverage(size_t{pixelWidth} * pixelHeight)
    {
        double x = width / svg.viewBox[2];
        double y = height / svg.viewBox[3];
        toPixels = {x, 0, 0, y, -svg.viewBox[0] * x, -svg.viewBox[1] * y};
    }

    std::vector<uint8_t> draw()
    {
        for (const Svg::Shape& shape : svg.shapes)
        {
            const Svg::Style& style = shape.style;
            Svg::Matrix matrix = toPixels * style.matrix;
            if (style.fill.shown)
            {
                std::vector<Polygon> polygons;
                for (const Svg::Contour& contour : shape.contours)
                {
                    polygons.push_back(moved(contour.points, matrix));
                }
                measure(polygons, style.evenOdd);
                blend(shape, style.fill, matrix);
            }
            if (style.stroke.shown && style.strokeWidth > 0)
            {
                std::vector<Polygon> polygons;
                for (const Svg::Contour& contour : shape.contours)
                {
                    // A width that isn't to be scaled is applied after scaling.
                    std::vector<Polygon> pieces =
                        outline(style.fixedWidth ? moved(contour.points, matrix) : contour.points, contour.closed, style);
                    for (Polygon& piece : pieces)
                    {
                        polygons.push_back(style.fixedWidth ? std::move(piece) : moved(piece, matrix));
                    }
                }
                // The pieces of a line overlap, and count once.
                for (Polygon& polygon : polygons)
                {
                    windOneWay(polygon);
                }
                measure(polygons, false);
                blend(shape, style.stroke, matrix);
            }
        }
        std::vector<uint8_t> bytes;
        bytes.reserve(pixels.size() * 4);
        for (const Svg::Color& pixel : pixels)
        {
            double scale = pixel.a > 0 ? 255 / pixel.a : 0;
            for (double channel : {pixel.r * scale, pixel.g * scale, pixel.b * scale, pixel.a * 255})
            {
                bytes.push_back(static_cast<uint8_t>(std::lround(std::clamp(channel, 0.0, 255.0))));
            }
        }
        return bytes;
    }

private:
    static Polygon moved(const std::vector<Point>& points, const Svg::Matrix& matrix)
    {
        Polygon result;
        result.reserve(points.size());
        std::ranges::transform(points, std::back_inserter(result), matrix);
        return result;
    }

    static void windOneWay(Polygon& polygon)
    {
        double area = 0;
        for (size_t i = 0; i < polygon.size(); ++i)
        {
            const Point& a = polygon[i];
            const Point& b = polygon[(i + 1) % polygon.size()];
            area += a.x * b.y - b.x * a.y;
        }
        if (area < 0)
        {
            std::ranges::reverse(polygon);
        }
    }

    // A line with a width, as polygons that together cover it: one for each
    // straight piece, and what goes at the corners and the ends.
    static std::vector<Polygon> outline(const std::vector<Point>& given, bool closed, const Svg::Style& style)
    {
        double half = style.strokeWidth / 2;
        std::vector<Point> points;
        for (const Point& p : given)
        {
            if (points.empty() || std::hypot(p.x - points.back().x, p.y - points.back().y) > 1e-9)
            {
                points.push_back(p);
            }
        }
        if (closed && points.size() > 1 &&
            std::hypot(points.front().x - points.back().x, points.front().y - points.back().y) <= 1e-9)
        {
            points.pop_back();
        }
        std::vector<Polygon> pieces;
        auto addDisc = [&](Point center) {
            Polygon disc;
            for (int i = 0; i < circleSteps; ++i)
            {
                double angle = 2 * std::numbers::pi * i / circleSteps;
                disc.push_back({center.x + half * std::cos(angle), center.y + half * std::sin(angle)});
            }
            pieces.push_back(std::move(disc));
        };
        if (points.size() < 2)
        {
            if (!points.empty() && style.cap == Svg::Cap::Round)
            {
                addDisc(points[0]);
            }
            return pieces;
        }

        size_t count = closed ? points.size() : points.size() - 1; // of straight pieces
        auto direction = [&](size_t i) {
            const Point& a = points[i];
            const Point& b = points[(i + 1) % points.size()];
            double length = std::hypot(b.x - a.x, b.y - a.y);
            return Point{(b.x - a.x) / length, (b.y - a.y) / length};
        };
        for (size_t i = 0; i < count; ++i)
        {
            Point a = points[i];
            Point b = points[(i + 1) % points.size()];
            Point d = direction(i);
            if (!closed && style.cap == Svg::Cap::Square)
            {
                a = i == 0 ? Point{a.x - d.x * half, a.y - d.y * half} : a;
                b = i + 1 == count ? Point{b.x + d.x * half, b.y + d.y * half} : b;
            }
            Point side = {-d.y * half, d.x * half};
            pieces.push_back({{a.x + side.x, a.y + side.y},
                              {b.x + side.x, b.y + side.y},
                              {b.x - side.x, b.y - side.y},
                              {a.x - side.x, a.y - side.y}});
        }
        if (!closed && style.cap == Svg::Cap::Round)
        {
            addDisc(points.front());
            addDisc(points.back());
        }
        for (size_t i = closed ? 0 : 1; i < count; ++i)
        {
            Point at = points[i];
            Point in = direction((i + count - 1) % count);
            Point out = direction(i);
            if (style.join == Svg::Join::Round)
            {
                addDisc(at);
                continue;
            }
            // The gap is on the outside of the turn.
            double turn = in.x * out.y - in.y * out.x;
            double side = turn > 0 ? -half : half;
            Point from = {at.x - in.y * side, at.y + in.x * side};
            Point to = {at.x - out.y * side, at.y + out.x * side};
            Polygon corner = {at, from, to};
            // How far the tip is from the corner, in half widths, is
            // 1 / cos(half the angle turned).
            double cosine = std::sqrt(std::max(0.0, (1 + in.x * out.x + in.y * out.y) / 2));
            if (style.join == Svg::Join::Miter && cosine > 1e-6 && 1 / cosine <= style.miterLimit)
            {
                Point middle = {(from.x + to.x) / 2 - at.x, (from.y + to.y) / 2 - at.y};
                double scale = 1 / (cosine * cosine);
                corner.insert(corner.begin() + 2, {at.x + middle.x * scale, at.y + middle.y * scale});
            }
            pieces.push_back(std::move(corner));
        }
        return pieces;
    }

    // Fills `coverage`: how much of each pixel is inside. Each row of pixels
    // is crossed by some lines, and along those it's exact.
    void measure(const std::vector<Polygon>& polygons, bool evenOdd)
    {
        std::ranges::fill(coverage, 0.0f);
        struct Crossing
        {
            double x;
            int winding;
        };
        std::vector<Crossing> crossings;
        for (uint32_t line = 0; line < height * rowSamples; ++line)
        {
            double y = (line + 0.5) / rowSamples;
            crossings.clear();
            for (const Polygon& polygon : polygons)
            {
                for (size_t i = 0; i < polygon.size(); ++i)
                {
                    const Point& a = polygon[i];
                    const Point& b = polygon[(i + 1) % polygon.size()];
                    if ((a.y <= y) != (b.y <= y))
                    {
                        crossings.push_back({a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x), a.y < b.y ? 1 : -1});
                    }
                }
            }
            std::ranges::sort(crossings, {}, &Crossing::x);
            int winding = 0;
            for (size_t i = 0; i + 1 < crossings.size(); ++i)
            {
                winding += crossings[i].winding;
                if (evenOdd ? winding % 2 != 0 : winding != 0)
                {
                    addSpan(line / rowSamples, crossings[i].x, crossings[i + 1].x);
                }
            }
        }
    }

    void addSpan(uint32_t row, double from, double to)
    {
        from = std::clamp(from, 0.0, static_cast<double>(width));
        to = std::clamp(to, 0.0, static_cast<double>(width));
        for (auto x = static_cast<uint32_t>(from); x < to; ++x)
        {
            double covered = std::min(to, x + 1.0) - std::max(from, static_cast<double>(x));
            coverage[size_t{row} * width + x] += static_cast<float>(covered / rowSamples);
        }
    }

    // Puts the paint over what's there, as far as `coverage` says.
    void blend(const Svg::Shape& shape, const Svg::Paint& paint, const Svg::Matrix& matrix)
    {
        const Svg::Gradient* gradient = nullptr;
        Svg::Matrix toGradient;
        if (!paint.gradient.empty())
        {
            gradient = &svg.gradients.find(paint.gradient)->second;
            toGradient = matrix.inverse();
            if (gradient->inBounds)
            {
                Point least = {1e9, 1e9};
                Point most = {-1e9, -1e9};
                for (const Svg::Contour& contour : shape.contours)
                {
                    for (const Point& p : contour.points)
                    {
                        least = {std::min(least.x, p.x), std::min(least.y, p.y)};
                        most = {std::max(most.x, p.x), std::max(most.y, p.y)};
                    }
                }
                if (!(most.x > least.x && most.y > least.y))
                {
                    return; // as the standard says
                }
                toGradient = Svg::Matrix{most.x - least.x, 0, 0, most.y - least.y, least.x, least.y}.inverse() *
                             toGradient;
            }
        }
        for (size_t i = 0; i < pixels.size(); ++i)
        {
            if (coverage[i] <= 0)
            {
                continue;
            }
            Svg::Color color = paint.color;
            if (gradient)
            {
                color = colorAt(*gradient, toGradient({static_cast<double>(i % width) + 0.5,
                                                       static_cast<double>(i / width) + 0.5}));
                color.a *= paint.color.a;
            }
            double alpha = color.a * shape.style.opacity * std::min(1.0, static_cast<double>(coverage[i]));
            Svg::Color& pixel = pixels[i]; // multiplied by its opacity
            pixel = {color.r * alpha + pixel.r * (1 - alpha), color.g * alpha + pixel.g * (1 - alpha),
                     color.b * alpha + pixel.b * (1 - alpha), alpha + pixel.a * (1 - alpha)};
        }
    }

    static Svg::Color colorAt(const Svg::Gradient& gradient, Point p)
    {
        double t = 1;
        const std::array<double, 5>& place = gradient.place;
        if (gradient.radial)
        {
            // Circles that grow from the focus (0) to the outer circle (1):
            // t is the one that goes through p.
            double r = place[2];
            Point d = {p.x - place[3], p.y - place[4]};
            Point e = {place[0] - place[3], place[1] - place[4]};
            double a = r * r - e.x * e.x - e.y * e.y;
            double b = d.x * e.x + d.y * e.y;
            if (a > 1e-12)
            {
                t = (std::sqrt(b * b + a * (d.x * d.x + d.y * d.y)) - b) / a;
            }
        }
        else
        {
            Point along = {place[2] - place[0], place[3] - place[1]};
            double length = along.x * along.x + along.y * along.y;
            t = length > 0 ? ((p.x - place[0]) * along.x + (p.y - place[1]) * along.y) / length : 1;
        }
        const std::vector<Svg::Gradient::Stop>& stops = gradient.stops;
        auto after = std::ranges::upper_bound(stops, t, {}, &Svg::Gradient::Stop::offset);
        if (after == stops.begin())
        {
            return stops.front().color;
        }
        if (after == stops.end())
        {
            return stops.back().color;
        }
        const Svg::Gradient::Stop& before = *(after - 1);
        double part = (t - before.offset) / (after->offset - before.offset);
        auto between = [part](double x, double y) { return x + (y - x) * part; };
        return {between(before.color.r, after->color.r), between(before.color.g, after->color.g),
                between(before.color.b, after->color.b), between(before.color.a, after->color.a)};
    }

    const Svg& svg;
    uint32_t width;
    uint32_t height;
    Svg::Matrix toPixels;
    std::vector<Svg::Color> pixels; // multiplied by their opacity
    std::vector<float> coverage;
};

std::vector<uint8_t> Svg::draw(uint32_t width, uint32_t height) const
{
    return SvgPainter(*this, width, height).draw();
}

} // namespace osmium::editor
