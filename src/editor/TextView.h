#pragma once

// A view of a file being edited (spec §13): line numbers in a gutter, the
// text beside them with its selections and carets, scrolled smoothly in
// pixels. It shows a TextState, keeps its caret in sight, and turns
// commands, typed text and the mouse into calls on it (TextViewInput.cpp).
// On the right are the minimap and the scrollbar (TextViewOverview.cpp).
// What language servers report is marked in it (TextViewProblems.cpp), and
// what they know about its code is shown when it's asked for
// (TextViewCode.cpp).
// Only the visible lines are read from the rope and laid out, each
// frame, so the cost of a frame doesn't depend on the file's size.

#include "core/Error.h"
#include "editor/Brackets.h"
#include "editor/Commands.h"
#include "editor/Completion.h"
#include "editor/FileProblems.h"
#include "editor/Finder.h"
#include "editor/Highlighter.h"
#include "editor/HoverText.h"
#include "editor/LanguageServers.h"
#include "editor/Overview.h"
#include "editor/Rename.h"
#include "editor/TextButtons.h"
#include "editor/TextPainter.h"
#include "editor/TextState.h"
#include "editor/Theme.h"
#include "render/Quad.h"
#include "ui/Widget.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace osmium::editor {

// Sizes, and how typing works; the colors are the Theme's.
struct TextViewStyle
{
    float fontSize = 14.0f;   // in logical units: multiplied by the display scale
    float lineSpacing = 1.4f; // line height, as a multiple of the font size
    size_t tabWidth = 4;
    float caretWidth = 2.0f; // logical units
    bool closePairs = true; // as the settings
    bool minimap = true;
};

class TextView : public ui::Widget
{
public:
    // `messagePainter` is for the message, which isn't a file's text.
    // `servers` must outlive it, or at least every event it gets.
    TextView(TextPainter& painter, TextPainter& messagePainter, const Theme& theme, LanguageServers& servers,
             TextViewStyle style = {});

    void setStyle(const TextViewStyle& style);
    // What to show (not owned; null for none), scrolled to where it was left.
    // `fileHighlighter` colors it, and goes with it, as do the file's
    // problems (null only if it is).
    void setTextState(TextState* state, Highlighter* fileHighlighter, const FileProblems* fileProblems);
    // Whose matches to mark in the text (not owned; null for none).
    void setFinder(const Finder* paneFinder)
    {
        finder = paneFinder;
    }
    // Which brackets to mark, and to go to (the same).
    void setBrackets(BracketMatcher* paneBrackets)
    {
        brackets = paneBrackets;
    }
    // The list of suggestions to draw, and to use (the same).
    void setCompletion(Completion* paneCompletion)
    {
        completion = paneCompletion;
    }
    // What gives names other ones (the same), and the shortcut of a command, to
    // show it.
    void setRename(Rename* sharedRename, std::function<std::string(std::string_view command)> commandKeys)
    {
        rename = sharedRename;
        keysOf = std::move(commandKeys);
    }
    // Called to rename the name at the cursor.
    void setOnRename(std::function<void()> callback)
    {
        onRename = std::move(callback);
    }
    // Called to go to where the name at the cursor is defined.
    void setOnGoToDefinition(std::function<void()> callback)
    {
        onGoToDefinition = std::move(callback);
    }
    // Called with something to tell the user.
    void setOnTell(std::function<void(const std::string& message, bool isError)> callback)
    {
        onTell = std::move(callback);
    }
    // Called after a command, typed text or the mouse moved a cursor or edited
    // the text (not for scrolling).
    void setOnChanged(std::function<void()> callback)
    {
        onChanged = std::move(callback);
    }
    // Called when it's given the keyboard focus.
    void setOnFocused(std::function<void()> callback)
    {
        onFocused = std::move(callback);
    }
    // Called when a command fails (the clipboard can't be written).
    void setOnError(std::function<void(const Error&)> callback)
    {
        onError = std::move(callback);
    }
    // Called for the wheel with Ctrl held, instead of scrolling.
    void setOnZoom(std::function<void(float notches)> callback)
    {
        onZoom = std::move(callback);
    }
    // Carets are hidden for half of each blink.
    void setCaretVisible(bool visible)
    {
        if (visible != caretVisible)
        {
            caretVisible = visible;
            requestRedraw();
        }
    }
    // Shown, centered, when there's no document (a hint).
    void setMessage(std::string text);

    // Scrolling. Pixels for the wheel and touchpad; lines, pages and
    // columns for keys. Clamped: the last line can scroll up to the top,
    // the widest line until its end is in view.
    void scrollByPixels(float dx, float dy);
    // Wheel notches (touchpads send fractions): three lines each.
    void scrollByWheel(float notchesX, float notchesY);
    void scrollByLines(float lines);
    void scrollByPages(float pages);
    void scrollByColumns(float columns);
    void scrollToStart();
    void scrollToEnd();

    // Scrolls just enough to bring the primary caret into view, with a
    // little room around it. After moves and edits.
    void revealCaret();
    // How many whole lines fit: what PageUp and PageDown move by.
    size_t pageLines() const;

    // The line and column nearest to a point, whether there's text or not.
    LineColumn placeAt(float x, float y) const;
    // The offset nearest to a point in the view, in pixels (clicks).
    size_t offsetAt(float x, float y) const;
    // Whether a point is over the text (not the gutter): the I-beam pointer.
    bool isOverText(float x, float y) const;
    // The primary caret's rectangle in pixels, for an input method's popup.
    ui::Rect caretRect() const;

    // Lays out the visible text into `list`. The painter's upload()
    // afterwards sends any new glyph images.
    Result<void> draw(render::DrawList& list) override;
    bool handleEvent(const platform::Event& event) override;
    bool runCommand(std::string_view name) override;
    std::string_view keyContext() const override
    {
        return editorContext;
    }
    bool takesFocus() const override
    {
        return true;
    }
    void focusGained() override;
    void pointerLeft() override;
    void pointerRested(float x, float y) override;
    platform::PointerShape pointerShape(float x, float y) const override;

protected:
    void layout() override;
    void displayScaleChanged() override;

private:
    // What a mouse drag selects by, set by the click that starts it.
    enum class DragUnit
    {
        None, // not dragging
        Character,
        Word,
        Line,
        Columns,
    };

    // A command, by name, and what it does.
    struct Action
    {
        std::string_view name;
        void (*run)(TextView& view);
        bool changes = true; // moves a cursor or edits: changed() follows
    };
    static const Action actions[];
    bool handleText(const std::string& text);
    bool handleMouseDown(const platform::Event& event);
    TextRange unitAt(size_t offset) const; // the word or line there, as dragUnit says
    void dragTo(size_t offset);
    // After a command that moved a cursor or edited.
    void changed();

    // Sizes in pixels at the current display scale.
    using Metrics = LineMetrics;
    Metrics metrics() const;
    // The gutter's width, and where the text's first column starts, from
    // the view's left edge. Drawing and the scroll limit both use these.
    float gutterWidth(const Metrics& m) const;
    float textOffset(const Metrics& m) const;
    float textRight() const; // where the text's part of the view ends
    // The vertical scroll in whole pixels (glyphs sit on whole pixels).
    double scrollPixelsY(const Metrics& m) const;
    void scrollBy(double lines, double columns);
    void clampScroll();
    Result<void> drawText(render::DrawList& list, std::string_view text, double x, float baseline, float left,
                          float right, render::Color color, uint16_t clip);

    // --- Problems ---
    render::Color colorOf(const Problem& problem) const;
    void findVisibleProblems(size_t start, size_t end);
    void underline(render::DrawList& list, const Problem& problem, float x0, float x1, float top, uint16_t clip);
    bool hasProblemAt(size_t offset) const;
    void showMessageAt(size_t offset, bool byPointer);
    void hideMessage();
    void pointerMoved(float x, float y);
    Result<void> drawMessage(render::DrawList& list);

    // --- Boxes over the text ---
    struct BoxLine
    {
        std::string text;
        std::vector<TextPainter::ColorSpan> colors; // or none, for the usual one
        bool isCode;
    };
    // A paragraph, perhaps with a mark of this color at its left.
    struct BoxPart
    {
        std::vector<BoxLine> lines;
        std::optional<render::Color> mark;
    };
    LineMetrics boxMetrics(bool isCode) const;
    float boxTextWidth(std::string_view text, bool isCode) const;
    float boxMarkWidth() const;
    float boxTextOffset(const std::vector<BoxPart>& parts) const; // from the box's left
    BoxPart boxPart(std::string_view text, float room, bool isCode) const;
    std::vector<BoxPart> partsOf(const HoverText& about, float room) const;
    ui::Size boxSize(const std::vector<BoxPart>& parts) const;
    void drawBoxFrame(render::DrawList& list, const ui::Rect& box, uint16_t clip);
    Result<void> drawBox(render::DrawList& list, const ui::Rect& box, const std::vector<BoxPart>& parts, uint16_t clip);
    // Where one of that size goes: below the offset's line, or above it if
    // there's more room.
    ui::Rect boxPlace(const ui::Size& size, size_t offset, float indent) const;

    // --- Code ---
    std::optional<size_t> characterAt(float x, float y) const; // that the point is on
    std::optional<size_t> nameAt(float x, float y) const;      // the same, if it's a name's
    void askAbout(size_t offset, bool byPointer);
    void cancelAbout();
    void tellNothingKnown(bool byPointer);
    void updateLink(const platform::Event& event);
    void removeLink();
    void colorLink(size_t lineStart); // in lineColors
    bool showsCompletion() const;
    bool runCompletionCommand(std::string_view name);
    bool handleCompletionMouse(const platform::Event& event);
    Result<void> drawCompletion(render::DrawList& list);
    Result<void> drawDocumentation(render::DrawList& list, uint16_t clip);
    bool refusesEdit() const; // as the file is read-only; says so

    // --- Renaming ---
    bool isRenaming() const; // the new name is typed in this view
    void nameEdited();
    bool runRenameCommand(std::string_view name);
    bool handleRenameMouse(const platform::Event& event);
    Result<void> drawRenameBox(render::DrawList& list);

    // --- Beside the text ---
    enum class OverviewPart
    {
        Minimap,
        Scrollbar,
    };
    float scrollbarWidth() const;
    float minimapWidth() const; // 0 if there's none
    ScrolledText scrolledText() const;
    float mapStep() const; // a line's height in the minimap
    MinimapLayout minimapLayout() const;
    ScrollbarLayout scrollbarLayout() const;
    void drawMinimap(render::DrawList& list);
    void drawScrollbar(render::DrawList& list);
    std::optional<OverviewPart> overviewAt(float x) const;
    void setOverviewHover(std::optional<OverviewPart> part);
    void grabOverview(OverviewPart part, float y);
    void dragOverview(float y);

    TextPainter& painter;
    TextPainter& messagePainter;
    const Theme& theme;
    TextViewStyle style;
    TextState* state = nullptr;
    Highlighter* highlighter = nullptr;
    const FileProblems* problems = nullptr;
    LanguageServers& servers;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true); // answers may come after it's gone
    Completion* completion = nullptr;
    Rename* rename = nullptr;
    std::function<std::string(std::string_view)> keysOf;
    const Finder* finder = nullptr;
    BracketMatcher* brackets = nullptr;
    std::function<void()> onChanged;
    std::function<void()> onFocused;
    std::function<void(const Error&)> onError;
    std::function<void(float notches)> onZoom;
    std::function<void()> onGoToDefinition;
    std::function<void()> onRename;
    std::function<void(const std::string&, bool)> onTell;
    DragUnit dragUnit = DragUnit::None;
    platform::MouseButton dragButton = platform::MouseButton::Left;
    TextRange dragOrigin; // the word or line the drag started on
    LineColumn dragCorner; // where one for columns started, and
    bool dragMoved = false; // whether it went anywhere: before, it's a click
    std::optional<OverviewPart> overviewDrag;
    std::optional<OverviewPart> overviewHover;
    float overviewGrabbedAt = 0; // from the top of its frame or thumb
    bool caretVisible = true;
    std::string message;
    // The box with what's reported at one place, and known about the name there.
    struct ShownMessage
    {
        size_t offset;
        bool byPointer;
        uint64_t problemsVersion;
        uint64_t textVersion;
        ui::Rect box = {}; // where it was drawn
        HoverText about = {};
        TextRange name = {}; // that it's about
    };
    std::optional<ShownMessage> shownMessage;
    // What was asked about a name, and isn't answered yet.
    struct AskedAbout
    {
        LanguageServers::Question question;
        TextRange word;
        bool byPointer;
    };
    std::optional<AskedAbout> askedAbout;
    // The name under the pointer, with Ctrl held.
    struct Link
    {
        TextRange word;
        uint64_t textVersion;
        LanguageServers::Question question; // 0 once it's answered
        bool leadsSomewhere = false;
    };
    std::optional<Link> link;
    // The completion list, as it was drawn.
    size_t completionTop = 0; // the first row in view
    uint64_t completionShown = 0; // its changeCount() then
    float completionWheel = 0; // fractions of a row
    ui::Rect completionBox;
    ui::Rect documentationBox;
    // The one below a name that's typed, as it was drawn.
    ui::Rect renameBox;
    TextButtons renameButtons;
    // Reused for each visible line.
    std::string lineText;
    std::vector<Lexer::Token> tokens;
    std::vector<TextPainter::ColorSpan> lineColors;
    std::vector<OverviewBar> overviewBars;
    std::vector<const Problem*> visibleProblems; // of the frame being drawn
};

} // namespace osmium::editor
