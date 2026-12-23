#pragma once

// Keeps the colors of all open files up to date (spec §8.4): gives each the
// language its name calls for, and has workers do what would take too long.

#include "editor/FileSession.h"
#include "editor/Languages.h"

#include <functional>

namespace osmium::editor {

class Highlighting
{
public:
    struct Host
    {
        std::function<void(FileSession::Job)> runInBackground;
        // Some text's colors are different now: update() is to be called, and
        // the text drawn again.
        std::function<void()> changed;
    };
    // Both must outlive it, and whatever its jobs return.
    Highlighting(Host host, FileSession& session, Languages& languages);

    // After anything that may have changed a text, a name or a language.
    void update();

private:
    Host host;
    FileSession& session;
    Languages& languages;
};

} // namespace osmium::editor
