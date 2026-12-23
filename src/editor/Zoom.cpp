#include "editor/Zoom.h"

#include <algorithm>
#include <iterator>
#include <ranges>

namespace osmium::editor {

namespace {

// In percent. Further apart when they're large, as in browsers.
constexpr int steps[] = {smallestZoom, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150, 175, 200, 225, 250, largestZoom};

int larger(int percent)
{
    const int* next = std::ranges::upper_bound(steps, percent);
    return next != std::end(steps) ? *next : largestZoom;
}

int smaller(int percent)
{
    const int* at = std::ranges::lower_bound(steps, percent);
    return at != std::begin(steps) ? *(at - 1) : smallestZoom;
}

// Of the files' text, in logical pixels, zoom included.
constexpr double smallestText = 4;
constexpr double largestText = 200;

} // namespace

std::optional<Zoom> zoomAfter(std::string_view command, Zoom zoom)
{
    if (command == "zoom.in")
    {
        zoom.everything = larger(zoom.everything);
    }
    else if (command == "zoom.out")
    {
        zoom.everything = smaller(zoom.everything);
    }
    else if (command == "zoom.textIn")
    {
        zoom.text = larger(zoom.text);
    }
    else if (command == "zoom.textOut")
    {
        zoom.text = smaller(zoom.text);
    }
    else if (command == "zoom.reset")
    {
        zoom = {};
    }
    else
    {
        return std::nullopt;
    }
    return zoom;
}

float zoomScale(const Zoom& zoom)
{
    return static_cast<float>(zoom.everything) / 100.0f;
}

float textSize(const Settings& settings, const Zoom& zoom)
{
    double scale = zoom.everything / 100.0;
    double shown = std::clamp(settings.fontSize * zoom.text / 100.0 * scale, smallestText, largestText);
    return static_cast<float>(shown / scale);
}

} // namespace osmium::editor
