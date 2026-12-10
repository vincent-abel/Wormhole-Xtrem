// Places the player bookmarked: a star system, or one planet of it, in a galaxy of a universe. They
// are kept in a small text file beside the saved position, one per line, so that the list survives
// from one game to the next and can be read or copied by hand.
//
// The Bookmarks class keeps the list and the state of its panel on the HUD. What it needs of the game
// comes in two ways: where the ship is, given with each call (BookmarkSituation), and a few requests
// and reports (BookmarkHost).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "audio/synth.h"
#include "core/math.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "game/settings.h"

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

// Where the ship is, as the bookmarks need to know it.
struct BookmarkSituation {
    uint64_t seed = 0;                     // of the universe
    const Universe* universe = nullptr;
    GalaxyCell galaxy;                     // the galaxy the ship is in
    const Galaxy* galaxyModel = nullptr;
    const StarSystem* system = nullptr;    // the system the ship is in; null between the stars
    dvec3 galLy;                           // where the ship is in its galaxy
    std::optional<Bookmark> here;          // the place the bookmark key would take, if any
    std::optional<Bookmark> probeLock;     // the world the probes have locked, when chosen in their list
    bool inWorld = false;                  // a world is loaded (not the title menu)
    bool onFoot = false;
    bool normalSpace = true;               // not in hyperspace
    bool hudShown = true;                  // the tab and the list may be shown (not at the gate's console)
};

// What the bookmarks ask of the game, and what they tell it.
class BookmarkHost {
public:
    // Make a place the target, so that the jump key goes there.
    virtual void targetGalaxy(const GalaxyDesc& galaxy, const std::string& name) = 0;
    virtual void targetStar(const StarId& id, const Star& star, const dvec3& posLy, double distanceLy, const std::string& name) = 0;
    virtual void targetPlanet(int planetIndex, const std::string& name) = 0;   // of the current system
    virtual void closeMenu() = 0;
    // The list has just opened: it takes the right of the screen, Backspace, the wheel and the cursor.
    virtual void listOpened() = 0;
    virtual std::string keyName(Action action) const = 0;
    virtual void notify(const std::string& text) = 0;
    virtual void sound(Sound sound) = 0;

protected:
    ~BookmarkHost() = default;
};

// The places of the HUD's tab and list that answer the mouse, as last drawn.
enum class BookmarkHit { Panel, Tab, Close, Go, Remove, Add };
struct BookmarkButton {
    float x, y, w, h;
    BookmarkHit hit;
    int row;          // Go and Remove: the bookmark, in the order of shown()
    bool contains(double px, double py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
// What a frame of the HUD drew: its buttons and, when the list was open, the rows it had room for.
struct BookmarkHudLayout {
    std::vector<BookmarkButton> buttons;
    int room = -1;    // -1: the list was not drawn
    int count = 0;    // bookmarks of the universe when it was
};

class Bookmarks {
public:
    // The rows of the open list: how many are shown, the first of them, and the one the keyboard is on
    // (count: the last row, which adds this place).
    struct Window {
        int visible, first, item;
    };
    // The keys of the open list.
    enum class Key { Close, Up, Down, Enter, Remove };

    explicit Bookmarks(BookmarkHost& host) : host_(host) {}

    // Reads the list from this file, where it is then kept; empty: kept nowhere (scripted runs).
    void useFile(const std::string& path);

    // The list.
    const std::vector<Bookmark>& all() const { return list_; }   // in every universe, in the order taken
    std::vector<size_t> shown(uint64_t seed) const { return bookmarksOfUniverse(list_, seed); }
    // True when a bookmark of that universe is at this place (a system: any of its bookmarks).
    bool marks(uint64_t seed, const GalaxyCell& galaxy, const StarId& star, int planet) const;
    // Where a bookmark is, as seen from here: in this system, so many light-years away, in another
    // galaxy, or in another universe.
    std::string where(const Bookmark& b, const BookmarkSituation& at) const;

    // The changes.
    void add(const BookmarkSituation& at);          // the world the probes locked, else this place
    void remove(size_t index);
    void goTo(size_t index, const BookmarkSituation& at);
    // Targets a place: the planet in this system, the star elsewhere in this galaxy (then the planet
    // on arrival), or the galaxy it is in.
    void target(const Bookmark& b, const BookmarkSituation& at);
    // The ship has entered a system: a bookmarked planet of it whose star was targeted is targeted.
    void enteredSystem(const BookmarkSituation& at);

    // The list on the HUD. It does not pause the game; the mouse and the arrow keys work in it.
    void open(const BookmarkSituation& at);
    void close() { open_ = false; }
    bool isOpen() const { return open_; }
    bool key(Key key, const BookmarkSituation& at);
    bool click(double x, double y, const BookmarkSituation& at);   // true when it was on the tab or the list
    void scroll(double dy);
    bool covers(double x, double y) const;           // the tab or the list, as last drawn
    void placed(BookmarkHudLayout layout);           // what the HUD drew this frame
    Window window(int room, int count) const;

private:
    void addPlace(const Bookmark& b, const BookmarkSituation& at);
    void store();

    BookmarkHost& host_;
    std::vector<Bookmark> list_;
    std::string path_;
    // A bookmarked planet whose star was targeted from elsewhere: on arrival in that system, the
    // planet becomes the target.
    std::optional<Bookmark> pending_;
    bool open_ = false;
    int item_ = 0;                  // the row the keyboard is on; the last one adds this place
    int scroll_ = 0;                // the first bookmark shown when they do not all fit
    int visible_ = 1;               // how many bookmarks the list had room for last frame
    std::vector<BookmarkButton> buttons_;
};

}  // namespace wx
