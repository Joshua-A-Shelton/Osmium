#include "editor/Overview.h"

#include "editor/Document.h"

#include <algorithm>

namespace osmium::editor {

MinimapLayout::MinimapLayout(const ScrolledText& text, float height, float lineHeight) : step(lineHeight)
{
    double tooMany = std::max(0.0, text.extent() - height / step);
    double moves = text.most() > 0 ? tooMany / text.most() : 0; // for a line of scrolling
    firstLine = text.top * moves;
    framePath = (1 - moves) * step;
    frameTop = static_cast<float>(text.top * framePath);
    frameHeight = static_cast<float>(text.visible * step);
}

double MinimapLayout::scrollFor(float newFrameTop) const
{
    return framePath > 0 ? newFrameTop / framePath : 0;
}

ScrollbarLayout::ScrollbarLayout(const ScrolledText& text, float viewHeight, float leastThumb)
    : extent(text.extent()), height(viewHeight), most(text.most())
{
    double thumb = std::min(height, std::max<double>(leastThumb, height * text.visible / extent));
    thumbHeight = static_cast<float>(thumb);
    thumbTop = static_cast<float>(most > 0 ? text.top / most * (height - thumb) : 0);
}

double ScrollbarLayout::scrollFor(float newThumbTop) const
{
    double path = height - thumbHeight;
    return path > 0 ? newThumbTop / path * most : 0;
}

void addBars(std::string_view line, std::span<const Lexer::Token> tokens, size_t tabWidth, size_t columns,
             std::vector<OverviewBar>& bars)
{
    size_t column = 0;
    size_t firstBar = bars.size();
    for (size_t offset = 0; offset < line.size() && column < columns;)
    {
        while (!tokens.empty() && tokens.front().end <= offset)
        {
            tokens = tokens.subspan(1);
        }
        LineCharacter placed = nextCharacter(line, offset, column, tabWidth);
        column += placed.width;
        if (placed.character == U' ' || placed.character == U'\t' || placed.width == 0)
        {
            continue;
        }
        TextKind kind = tokens.empty() ? TextKind::Plain : tokens.front().kind;
        bool goesOn = bars.size() > firstBar && bars.back().kind == kind &&
                      bars.back().column + bars.back().width == placed.column;
        if (goesOn)
        {
            bars.back().width += placed.width;
        }
        else
        {
            bars.push_back({placed.column, placed.width, kind});
        }
    }
}

} // namespace osmium::editor
