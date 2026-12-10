#include "game/bookmarks.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "core/format.h"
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

// ---- The list ----------------------------------------------------------------------------------

void Bookmarks::useFile(const std::string& path) {
    path_ = path;
    if (path_.empty()) return;
    std::string error;
    readBookmarks(path_, list_, error);
}

void Bookmarks::store() {
    if (path_.empty()) return;
    std::string error;
    if (!writeBookmarks(path_, list_, error)) host_.notify("Bookmarks not saved: " + error);
}

bool Bookmarks::marks(uint64_t seed, const GalaxyCell& galaxy, const StarId& star, int planet) const {
    for (const Bookmark& b : list_)
        if (b.seed == seed && b.galaxy == galaxy && b.star == star && (planet < 0 || b.planet == planet)) return true;
    return false;
}

std::string Bookmarks::where(const Bookmark& b, const BookmarkSituation& at) const {
    if (b.seed != at.seed) return fmt("universe %llu", static_cast<unsigned long long>(b.seed));
    if (!(b.galaxy == at.galaxy)) {
        const std::optional<GalaxyDesc> desc = at.universe->galaxyAt(b.galaxy);
        return desc ? desc->name + " galaxy" : std::string("another galaxy");
    }
    if (at.system && at.system->id == b.star) return b.planet >= 0 ? "this system" : "here";
    const std::vector<Star> cell = at.galaxyModel->generateCell(b.star.cell);
    if (b.star.index >= cell.size()) return "lost";
    const double ly = length(Galaxy::starPosition(b.star.cell, cell[b.star.index]) - at.galLy);
    return ly < 10.0 ? fmt("%.1f ly", ly) : fmt("%.0f ly", ly);
}

// ---- The changes -------------------------------------------------------------------------------

void Bookmarks::add(const BookmarkSituation& at) {
    // A world the probes have just locked, when it is the one chosen in their list; else this place.
    if (at.probeLock && !at.onFoot) {
        addPlace(*at.probeLock, at);
        return;
    }
    if (!at.here) {
        host_.notify("Fly into a star system to bookmark it");
        return;
    }
    addPlace(*at.here, at);
}

void Bookmarks::addPlace(const Bookmark& b, const BookmarkSituation& at) {
    for (const Bookmark& old : list_)
        if (samePlace(old, b)) {
            host_.notify("Already bookmarked: " + old.name);
            return;
        }
    if (shown(at.seed).size() >= kMaxBookmarks || list_.size() >= kMaxBookmarksInFile) {
        host_.notify(fmt("Bookmarks full (%d in this universe): remove one in the list (%s)", int(kMaxBookmarks),
                         host_.keyName(Action::BookmarksList).c_str()));
        return;
    }
    list_.push_back(b);
    store();
    host_.sound(Sound::Target);
    host_.notify("Bookmarked: " + b.name + "  -  " + host_.keyName(Action::BookmarksList) + " lists the bookmarks");
}

void Bookmarks::remove(size_t index) {
    if (index >= list_.size()) return;
    host_.notify("Bookmark removed: " + list_[index].name);
    list_.erase(list_.begin() + long(index));
    store();
}

void Bookmarks::goTo(size_t index, const BookmarkSituation& at) {
    if (index >= list_.size()) return;
    target(list_[index], at);
}

// GCC 15 reports the copy of an optional's strings below as maybe uninitialized (a false positive of
// its inliner); the value is fully built before it is copied.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
void Bookmarks::target(const Bookmark& b, const BookmarkSituation& at) {
    const std::string jump = host_.keyName(Action::Jump);
    if (b.seed != at.seed) {
        host_.notify(fmt("%s is in another universe: start New galaxy with seed %llu first", b.name.c_str(), static_cast<unsigned long long>(b.seed)));
        return;
    }
    if (!at.normalSpace) {
        host_.notify("Wait for the end of the jump");
        return;
    }
    if (!(b.galaxy == at.galaxy)) {
        const std::optional<GalaxyDesc> desc = at.universe->galaxyAt(b.galaxy);
        if (!desc) {
            host_.notify("This bookmark's galaxy no longer exists");
            return;
        }
        const std::string name = desc->name + " galaxy";
        host_.targetGalaxy(*desc, name);
        host_.closeMenu();
        host_.notify(name + " targeted  -  " + jump + " to jump, then pick the bookmark again");
        return;
    }
    if (at.system && at.system->id == b.star) {
        if (b.planet >= 0 && b.planet < int(at.system->planets.size())) {
            host_.targetPlanet(b.planet, at.system->planets[size_t(b.planet)].name);
            host_.closeMenu();
            host_.notify(b.name + " targeted  -  " + jump + " to jump there");
        } else {
            host_.closeMenu();
            host_.notify("You are in " + b.name);
        }
        return;
    }
    const std::vector<Star> cell = at.galaxyModel->generateCell(b.star.cell);
    if (b.star.index >= cell.size()) {
        host_.notify("This bookmark's star no longer exists");
        return;
    }
    const Star& star = cell[b.star.index];
    const dvec3 pos = Galaxy::starPosition(b.star.cell, star);
    host_.targetStar(b.star, star, pos, length(pos - at.galLy), at.galaxyModel->starName(b.star));
    pending_.reset();
    if (b.planet >= 0) pending_ = b;
    host_.closeMenu();
    host_.sound(Sound::Target);
    host_.notify(b.name + " targeted  -  " + jump + " to jump" + (b.planet >= 0 ? " to its star, then again to the planet" : ""));
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

void Bookmarks::enteredSystem(const BookmarkSituation& at) {
    if (!pending_ || !at.system || !(pending_->star == at.system->id)) return;
    const Bookmark b = *pending_;
    pending_.reset();
    if (b.planet >= 0 && b.planet < int(at.system->planets.size())) {
        host_.targetPlanet(b.planet, at.system->planets[size_t(b.planet)].name);
        host_.notify("Bookmark: " + b.name + " targeted  -  " + host_.keyName(Action::Jump) + " to jump there");
    }
}

// ---- The list on the HUD -----------------------------------------------------------------------

void Bookmarks::open(const BookmarkSituation& at) {
    if (!at.inWorld || !at.hudShown) return;
    open_ = true;
    host_.listOpened();
}

// Up and Down choose, Enter goes (or adds this place), Delete removes, Esc closes.
bool Bookmarks::key(Key key, const BookmarkSituation& at) {
    const std::vector<size_t> list = shown(at.seed);
    const int count = int(list.size()) + 1;      // the bookmarks, then "Bookmark this place"
    item_ = std::clamp(item_, 0, count - 1);
    switch (key) {
        case Key::Close: close(); return true;
        case Key::Up:
        case Key::Down:
            item_ = (item_ + (key == Key::Up ? count - 1 : 1)) % count;
            if (item_ < count - 1) {      // keep it in sight
                if (item_ < scroll_) scroll_ = item_;
                if (item_ >= scroll_ + visible_) scroll_ = item_ - visible_ + 1;
            }
            return true;
        case Key::Enter:
            if (item_ < count - 1) {
                close();
                goTo(list[size_t(item_)], at);
            } else {
                add(at);
                item_ = int(shown(at.seed).size());    // stays on this row
            }
            return true;
        case Key::Remove:
            if (item_ < count - 1) remove(list[size_t(item_)]);
            return true;
    }
    return false;
}

bool Bookmarks::covers(double x, double y) const {
    return std::any_of(buttons_.begin(), buttons_.end(), [&](const BookmarkButton& b) { return b.contains(x, y); });
}

// A click on the tab opens or closes the list; on a bookmark it targets it and closes the list.
bool Bookmarks::click(double x, double y, const BookmarkSituation& at) {
    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {     // the topmost first
        const BookmarkButton b = *it;
        if (!b.contains(x, y)) continue;
        const std::vector<size_t> list = shown(at.seed);
        const bool valid = b.row >= 0 && b.row < int(list.size());
        switch (b.hit) {
            case BookmarkHit::Panel: break;
            case BookmarkHit::Tab:
                if (open_) close();
                else open(at);
                break;
            case BookmarkHit::Close: close(); break;
            case BookmarkHit::Go:
                if (valid) {
                    close();
                    goTo(list[size_t(b.row)], at);
                }
                break;
            case BookmarkHit::Remove:
                if (valid) {
                    item_ = b.row;
                    remove(list[size_t(b.row)]);
                }
                break;
            case BookmarkHit::Add:
                add(at);
                item_ = int(shown(at.seed).size());    // stays on this row
                break;
        }
        return true;
    }
    return false;
}

void Bookmarks::scroll(double dy) { scroll_ = std::max(0, scroll_ - (dy > 0 ? 1 : (dy < 0 ? -1 : 0))); }

Bookmarks::Window Bookmarks::window(int room, int count) const {
    const int visible = std::min(count, room);
    return {visible, std::clamp(scroll_, 0, std::max(0, count - visible)), std::clamp(item_, 0, count)};
}

void Bookmarks::placed(BookmarkHudLayout layout) {
    buttons_ = std::move(layout.buttons);
    if (layout.room < 0) return;
    visible_ = layout.room;
    const Window w = window(layout.room, layout.count);
    item_ = w.item;
    scroll_ = w.first;
}

}  // namespace wx
