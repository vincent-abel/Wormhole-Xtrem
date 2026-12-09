// Places the player bookmarked: a star system, or one planet of it, in a galaxy of a universe. They
// are kept in a small text file beside the saved position, one per line, so that the list survives
// from one game to the next and can be read or copied by hand.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/universe.h"

namespace wx {

struct Bookmark {
    std::string name;      // shown in the menu: the planet's or the star's name when it was taken
    uint64_t seed = 0;     // the universe
    GalaxyCell galaxy;     // the galaxy, by its universe cell
    StarId star;           // the system
    int planet = -1;       // index of the planet in the system, or -1 for the system itself
};

constexpr size_t kMaxBookmarks = 30;         // in one universe
constexpr size_t kMaxBookmarksInFile = 3000;  // all universes together

// The bookmarks of one universe, as indices into the whole list, in their order.
std::vector<size_t> bookmarksOfUniverse(const std::vector<Bookmark>& bookmarks, uint64_t seed);

// True when two bookmarks name the same place, whatever their names.
bool samePlace(const Bookmark& a, const Bookmark& b);

// Where the bookmarks are kept unless told otherwise: bookmarks.txt beside the saved position.
std::string defaultBookmarksPath();

// Writes the list, creating the directory if needed. Returns false and sets `error` on failure.
bool writeBookmarks(const std::string& path, const std::vector<Bookmark>& bookmarks, std::string& error);
// Reads it back. Returns false and sets `error` when the file is missing or damaged; `bookmarks` is
// then left as it was.
bool readBookmarks(const std::string& path, std::vector<Bookmark>& bookmarks, std::string& error);

}  // namespace wx
