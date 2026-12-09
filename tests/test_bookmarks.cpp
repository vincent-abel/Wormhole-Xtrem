// Bookmarks must come back exactly as they were written, names with spaces included, and a damaged
// file must be refused without touching the list.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "game/bookmarks.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "wormhole-xtrem-test-bookmarks";
    std::filesystem::remove_all(dir);
    const std::string path = (dir / "deep" / "bookmarks.txt").string();

    Bookmark star;
    star.name = "Steirria-776";
    star.seed = 18446744073709551557ull;
    star.galaxy = {-3, 0, 12};
    star.star = {{2, -40, 7, 113}, 4096};
    Bookmark planet = star;
    planet.name = "New Aethel  -  the blue one";
    planet.planet = 3;
    CHECK(samePlace(star, star) && !samePlace(star, planet));

    std::string error;
    CHECK(writeBookmarks(path, {star, planet}, error));
    std::vector<Bookmark> back;
    CHECK(readBookmarks(path, back, error));
    CHECK(back.size() == 2);
    if (back.size() == 2) {
        CHECK(samePlace(back[0], star) && back[0].name == star.name);
        CHECK(samePlace(back[1], planet) && back[1].name == planet.name);
    }

    // Each universe sees only its own bookmarks.
    Bookmark other = star;
    other.seed = 7;
    const std::vector<Bookmark> mixed = {star, other, planet};
    const std::vector<size_t> mine = bookmarksOfUniverse(mixed, star.seed), theirs = bookmarksOfUniverse(mixed, 7);
    CHECK(mine.size() == 2 && mine[0] == 0 && mine[1] == 2);
    CHECK(theirs.size() == 1 && theirs[0] == 1);
    CHECK(bookmarksOfUniverse(mixed, 99).empty());

    // An empty list is a valid file.
    CHECK(writeBookmarks(path, {}, error));
    CHECK(readBookmarks(path, back, error) && back.empty());

    // Missing or damaged files are refused and leave the list alone.
    std::vector<Bookmark> kept = {star};
    CHECK(!readBookmarks((dir / "absent.txt").string(), kept, error) && kept.size() == 1);
    {
        std::ofstream out(path, std::ios::trunc);
        out << "wormhole-xtrem bookmarks 1\nbookmark 1 2 3\n";
    }
    CHECK(!readBookmarks(path, kept, error) && kept.size() == 1);
    {
        std::ofstream out(path, std::ios::trunc);
        out << "something else\n";
    }
    CHECK(!readBookmarks(path, kept, error) && kept.size() == 1);

    // The list is kept beside the saved position.
    CHECK(std::filesystem::path(defaultBookmarksPath()).filename() == "bookmarks.txt");

    std::filesystem::remove_all(dir);
    if (failures == 0) std::printf("bookmarks: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
