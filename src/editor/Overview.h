#pragma once

// What's beside a file's text (spec §8.6): the minimap, which shows its lines
// as small colored bars, and the scrollbar. Here is where everything goes;
// TextViewOverview.cpp draws it and handles the mouse.
//
// Everything is in pixels from the view's top. The text can be scrolled until
// its last line is at the top, so what can be seen is longer than the text.

#include "editor/Lexer.h"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace osmium::editor {

struct ScrolledText
{
    double lines = 1;   // there are
    double visible = 1; // fit in the view, with a fraction
    double top = 0;     // the line at the view's top

    double most() const // that `top` can be
    {
        return lines - 1;
    }
    double extent() const
    {
        return most() + visible;
    }
};

// Lines have the same size however many there are. If they don't fit, the
// minimap moves along, and is at its end when the text is.
struct MinimapLayout
{
    MinimapLayout(const ScrolledText& text, float height, float lineHeight);

    double firstLine; // at the top, with a fraction
    float frameTop;   // around the lines in the view
    float frameHeight;

    double lineAt(float y) const
    {
        return firstLine + y / step;
    }
    // How far the text is scrolled when the frame's top is there.
    double scrollFor(float newFrameTop) const;

private:
    double step;      // a line's height
    double framePath; // how far the frame goes for a line of scrolling
};

// The whole text, squeezed into the view's height.
struct ScrollbarLayout
{
    ScrollbarLayout(const ScrolledText& text, float height, float leastThumb);

    float thumbTop;
    float thumbHeight;

    float yOf(double line) const // for marks
    {
        return static_cast<float>(line / extent * height);
    }
    double lineAt(float y) const
    {
        return y / height * extent;
    }
    double scrollFor(float newThumbTop) const;

private:
    double extent;
    double height;
    double most;
};

// A stretch of a line in one color, without blanks.
struct OverviewBar
{
    size_t column;
    size_t width;
    TextKind kind;
    bool operator==(const OverviewBar&) const = default;
};
// Those of a line's first columns.
void addBars(std::string_view line, std::span<const Lexer::Token> tokens, size_t tabWidth, size_t columns,
             std::vector<OverviewBar>& bars);

} // namespace osmium::editor
