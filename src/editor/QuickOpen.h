#pragma once

// Quick open (spec §10.6): the folder's files in a Picker, found by typing
// part of a name.
//
// The QuickOpen is there all the time. It keeps the list of files from one
// time to the next, and which files were in front recently. Each time the
// box opens, it makes a QuickOpenList for it, and lists the files again; the
// list from before does until that's done. Listing and matching are done by
// workers.

#include "editor/PickerList.h"
#include "project/FileList.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace osmium::editor {

class QuickOpenList;

class QuickOpen
{
public:
    // A job runs on another thread and returns what to do with its result,
    // which then runs on the main thread, but not after this is gone.
    using Job = std::function<std::function<void()>()>;

    struct Host
    {
        std::function<void(Job)> runInBackground;
        std::function<void(const std::string& message)> tell; // the user
        std::filesystem::path userIgnoreFile;                 // see project::Project
    };

    explicit QuickOpen(Host host);
    ~QuickOpen();
    QuickOpen(const QuickOpen&) = delete; // jobs refer back to it
    QuickOpen& operator=(const QuickOpen&) = delete;

    void setFolder(const std::filesystem::path& folder); // the one that's open
    void wasInFront(const std::filesystem::path& file);
    void renamed(const std::filesystem::path& from, const std::filesystem::path& to);

    // For a box that's being opened. `current` is the file the user is
    // looking at, or empty: it's not among the recent ones, so the first of
    // those is the one to go back to.
    std::shared_ptr<PickerList> open(const std::filesystem::path& current);
    // The file for a row's choice.
    std::filesystem::path fileOf(const std::string& choice) const;

private:
    friend class QuickOpenList;
    void startListing();

    Host host;
    std::filesystem::path folder; // empty: none is open
    std::shared_ptr<const project::FileList> files; // null until it was listed once
    std::vector<std::filesystem::path> recent;      // the latest first
    // The listing that's under way: set, it gives up. Null if there's none.
    std::shared_ptr<std::atomic<bool>> cancelListing;
    std::vector<std::weak_ptr<QuickOpenList>> lists; // those that may still be shown
};

class QuickOpenList : public PickerList, public std::enable_shared_from_this<QuickOpenList>
{
public:
    QuickOpenList(QuickOpen& owner, std::vector<std::string> recent);

    std::string_view prompt() const override
    {
        return "Type to find a file";
    }
    std::string_view emptyText() const override;
    void setQuery(std::string_view query) override;
    bool isReady() const override;

private:
    friend class QuickOpen;
    // Looks for the query, or does so again once the search that's under way
    // is done. So there's never more than one, however fast the user types.
    void search();
    void show(std::span<const project::FoundFile> found, bool sameQuery);

    QuickOpen& owner;
    std::vector<std::string> recent; // as listed
    std::string query;
    std::string shownQuery; // what the rows are for
    bool hasShown = false;  // any rows yet
    bool searching = false;
    bool searchAgain = false;
};

} // namespace osmium::editor
