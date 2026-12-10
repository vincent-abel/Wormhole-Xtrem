#include "game/bookmarks.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/paths.h"
#include "game/savegame.h"

namespace wx {

namespace {
constexpr const char* kHeader = "wormhole-xtrem bookmarks 1";
}  // namespace

bool samePlace(const Bookmark& a, const Bookmark& b) {
    return a.seed == b.seed && a.galaxy == b.galaxy && a.star == b.star && a.planet == b.planet;
}

std::vector<size_t> bookmarksOfUniverse(const std::vector<Bookmark>& bookmarks, uint64_t seed) {
    std::vector<size_t> found;
    for (size_t i = 0; i < bookmarks.size(); ++i)
        if (bookmarks[i].seed == seed) found.push_back(i);
    return found;
}

std::string defaultBookmarksPath() {
    return utf8Path(fsPath(defaultSavePath()).parent_path() / "bookmarks.txt");
}

bool writeBookmarks(const std::string& path, const std::vector<Bookmark>& bookmarks, std::string& error) {
    std::error_code ec;
    const std::filesystem::path file = fsPath(path);
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(fsPath(path), std::ios::trunc);
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    out << kHeader << "\n";
    // One line each: seed, galaxy cell, star cell and index, planet, then the name to the end of the line.
    for (const Bookmark& b : bookmarks) {
        out << "bookmark " << b.seed << ' ' << b.galaxy.x << ' ' << b.galaxy.y << ' ' << b.galaxy.z << ' '
            << b.star.cell.level << ' ' << b.star.cell.x << ' ' << b.star.cell.y << ' ' << b.star.cell.z << ' '
            << b.star.index << ' ' << b.planet << ' ' << b.name << "\n";
    }
    out.flush();
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

bool readBookmarks(const std::string& path, std::vector<Bookmark>& bookmarks, std::string& error) {
    std::ifstream in(fsPath(path));
    if (!in) {
        error = "no bookmarks in " + path;
        return false;
    }
    std::string line;
    if (!std::getline(in, line) || line != kHeader) {
        error = path + " is not a bookmarks file";
        return false;
    }
    std::vector<Bookmark> read;
    int number = 1;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty()) continue;
        std::istringstream fields(line);
        std::string word;
        Bookmark b;
        if (!(fields >> word) || word != "bookmark" ||
            !(fields >> b.seed >> b.galaxy.x >> b.galaxy.y >> b.galaxy.z >> b.star.cell.level >> b.star.cell.x >>
              b.star.cell.y >> b.star.cell.z >> b.star.index >> b.planet) ||
            b.planet < -1) {
            error = path + ": line " + std::to_string(number) + " is damaged";
            return false;
        }
        std::getline(fields >> std::ws, b.name);
        if (b.name.empty()) b.name = "Bookmark";
        if (read.size() < kMaxBookmarksInFile) read.push_back(std::move(b));
    }
    bookmarks = std::move(read);
    return true;
}

}  // namespace wx
