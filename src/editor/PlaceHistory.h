#pragma once

// The places the user has jumped away from, to go back to (spec §8.1), in all
// windows and panes. Another file is always a jump; within one, whoever moves
// the cursor says whether it is (TextState::jump).

#include "editor/PlaceMarks.h"
#include "editor/Workspace.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace osmium::editor {

class PlaceHistory
{
public:
    explicit PlaceHistory(const Workspace& workspace); // which must outlive it

    struct Place
    {
        uint64_t pane;
        uint64_t file; // while it's open; else:
        std::filesystem::path path;
        bool readOnly;
        PlaceMark offset;
    };

    // After the cursor may have moved, or another file may be in front.
    void update();
    // That file is about to be opened, to go to a place in it. Until the cursor
    // is there, which is a jump, where it was in that file doesn't count.
    // The same goes for the place that go() returns.
    void expect(const std::filesystem::path& file);
    void clear();

    // Where to go for Back or Forward; nothing if there's no such place. The
    // next jump is the one that leads there.
    std::optional<Place> go(bool forward);

private:
    std::optional<Place> now() const;
    bool isSame(const Place& a, const Place& b) const;
    static void add(std::vector<Place>& places, Place place);

    const Workspace& workspace;
    std::optional<Place> here; // as of the last update()
    std::vector<Place> behind; // the latest last
    std::vector<Place> ahead;  // the next one last
    std::optional<std::filesystem::path> expected;
    bool isGoing = false; // to one of them: that's no new place
};

} // namespace osmium::editor
