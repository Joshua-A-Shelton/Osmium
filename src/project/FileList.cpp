#include "project/FileList.h"

#include "core/File.h"
#include "core/Fuzzy.h"
#include "project/FileTree.h"

#include <algorithm>
#include <optional>
#include <system_error>
#include <tuple>
#include <unordered_map>

namespace osmium::project {

namespace {

// --- Listing ----------------------------------------------------------------------

struct Listing
{
    FileList files;
    const std::atomic<bool>& cancelled;
    size_t most;

    // `prefix`: the folder's own listed path with a "/" after it, or "".
    void addFrom(const std::filesystem::path& folder, const std::string& prefix, Ignores ignores)
    {
        Result<Contents> contents = readFolder(folder, std::move(ignores));
        if (!contents)
        {
            return;
        }
        for (const Entry& entry : contents->entries)
        {
            if (cancelled || files.isCut)
            {
                return;
            }
            if (entry.isIgnored || (entry.isFolder && entry.isLink))
            {
                continue;
            }
            std::string path = prefix + pathText(entry.name);
            if (entry.isFolder)
            {
                std::filesystem::path below = folder / entry.name;
                addFrom(below, path + "/", contents->ignores.inside(below, false));
            }
            else if (files.size() == most)
            {
                files.isCut = true;
            }
            else
            {
                files.add(path);
            }
        }
    }
};

// --- Finding ----------------------------------------------------------------------

struct Match
{
    bool inName = false; // it took no folder
    size_t length = 0;   // of what it was matched against
    FuzzyMatch match;    // positions in the whole path
};

std::optional<Match> matchFile(std::string_view query, std::string_view path)
{
    size_t nameStart = path.rfind('/') + 1; // 0 if there's none
    std::string_view name = path.substr(nameStart);
    if (std::optional<FuzzyMatch> match = fuzzyMatch(query, name))
    {
        for (size_t& position : match->positions)
        {
            position += nameStart;
        }
        return Match{true, name.size(), std::move(*match)};
    }
    if (std::optional<FuzzyMatch> match = fuzzyMatch(query, path))
    {
        return Match{false, path.size(), std::move(*match)};
    }
    return std::nullopt;
}

std::filesystem::path fullPath(const std::filesystem::path& folder, const std::string& listed)
{
    return folder / std::u8string(listed.begin(), listed.end()); // a whole path stays as it is
}

} // namespace

FileList listFiles(const std::filesystem::path& folder, const std::filesystem::path& userIgnoreFile,
                   const std::atomic<bool>& cancelled, size_t most)
{
    Listing listing{{}, cancelled, most};
    listing.addFrom(folder, "", Ignores::of(folder, userIgnoreFile));
    return std::move(listing.files);
}

std::string listedPath(const std::filesystem::path& path, const std::filesystem::path& folder)
{
    bool isInside = !folder.empty() && isWithin(path, folder);
    std::u8string text = (isInside ? path.lexically_relative(folder) : path).generic_u8string();
    return {text.begin(), text.end()};
}

bool isListedBefore(std::string_view a, std::string_view b)
{
    while (true)
    {
        size_t endOfA = a.find('/');
        size_t endOfB = b.find('/');
        bool isFolderA = endOfA != std::string_view::npos;
        bool isFolderB = endOfB != std::string_view::npos;
        std::string_view nameA = a.substr(0, endOfA);
        std::string_view nameB = b.substr(0, endOfB);
        if (isFolderA != isFolderB)
        {
            return isFolderA;
        }
        if (nameA != nameB)
        {
            std::string keyA = lowerCase(std::string(nameA));
            std::string keyB = lowerCase(std::string(nameB));
            return keyA != keyB ? keyA < keyB : nameA < nameB;
        }
        if (!isFolderA)
        {
            return false;
        }
        a.remove_prefix(endOfA + 1);
        b.remove_prefix(endOfB + 1);
    }
}

std::vector<FoundFile> findFiles(const FileList& files, const std::filesystem::path& folder,
                                 std::span<const std::string> recent, std::string_view query, size_t most)
{
    // Where each recent file is among them, counting from the latest.
    std::unordered_map<std::string_view, size_t> places;
    for (const std::string& path : recent)
    {
        places.emplace(path, places.size());
    }
    const size_t notRecent = places.size();

    struct Candidate
    {
        std::string_view path;
        size_t place;
        int score = 0;
        bool inName = false;
        size_t length = 0;
    };
    std::vector<Candidate> candidates;
    bool typed = query.find_first_not_of(' ') != std::string_view::npos;
    auto consider = [&](std::string_view path, size_t place) {
        if (!typed)
        {
            candidates.push_back({path, place});
        }
        else if (std::optional<Match> found = matchFile(query, path))
        {
            candidates.push_back({path, place, found->match.score, found->inName, found->length});
        }
    };
    std::vector<bool> listed(notRecent, false);
    for (size_t i = 0; i < files.size(); ++i)
    {
        auto found = places.empty() ? places.end() : places.find(files[i]);
        size_t place = found != places.end() ? found->second : notRecent;
        if (place != notRecent)
        {
            listed[place] = true;
        }
        consider(files[i], place);
    }
    for (const std::string& path : recent)
    {
        std::error_code unknown;
        size_t place = places.at(path);
        if (!listed[place] && std::filesystem::is_regular_file(fullPath(folder, path), unknown))
        {
            listed[place] = true;
            consider(path, place);
        }
    }

    // Better ones have the smaller key. If that's the same, the order they're
    // in decides.
    auto key = [&](const Candidate& each) {
        return std::tuple(!each.inName, -each.score, each.place, each.length);
    };
    size_t count = std::min(most, candidates.size());
    std::vector<uint32_t> order(candidates.size());
    for (size_t i = 0; i < order.size(); ++i)
    {
        order[i] = static_cast<uint32_t>(i);
    }
    std::ranges::partial_sort(order, order.begin() + static_cast<std::ptrdiff_t>(count), [&](uint32_t a, uint32_t b) {
        return std::pair(key(candidates[a]), a) < std::pair(key(candidates[b]), b);
    });

    std::vector<FoundFile> found;
    found.reserve(count);
    for (size_t i = 0; i < count; ++i)
    {
        // Matched again, as keeping every match's positions takes memory.
        std::string_view path = candidates[order[i]].path;
        std::optional<Match> match = typed ? matchFile(query, path) : std::nullopt;
        found.push_back({std::string(path), match ? std::move(match->match.positions) : std::vector<size_t>()});
    }
    return found;
}

} // namespace osmium::project
