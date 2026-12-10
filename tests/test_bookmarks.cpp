// Bookmarks must come back exactly as they were written, names with spaces included, and a damaged
// file must be refused without touching the list. The Bookmarks module, on its own against a fake
// game, adds, targets, lists and removes them.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/paths.h"
#include "galaxy/real_stars.h"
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

void testFile() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / fsPath("wormhole-xtrem-test-bookmarks-José-ж");
    std::filesystem::remove_all(dir);
    const std::string path = utf8Path(dir / "deep" / "bookmarks.txt");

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
    CHECK(!readBookmarks(utf8Path(dir / "absent.txt"), kept, error) && kept.size() == 1);
    {
        std::ofstream out(fsPath(path), std::ios::trunc);
        out << "wormhole-xtrem bookmarks 1\nbookmark 1 2 3\n";
    }
    CHECK(!readBookmarks(path, kept, error) && kept.size() == 1);
    {
        std::ofstream out(fsPath(path), std::ios::trunc);
        out << "something else\n";
    }
    CHECK(!readBookmarks(path, kept, error) && kept.size() == 1);

    // The list is kept beside the saved position.
    CHECK(std::filesystem::path(defaultBookmarksPath()).filename() == "bookmarks.txt");

    // The default list under a home whose name is not ASCII, as for a Windows user named José.
    {
        const std::string home = utf8Path(dir / fsPath("José"));
#ifdef _WIN32
        CHECK(setEnvironment("APPDATA", home));
#else
        CHECK(setEnvironment("XDG_DATA_HOME", home));
#endif
        CHECK(defaultBookmarksPath() == home + "/wormhole-xtrem/bookmarks.txt");
        CHECK(writeBookmarks(defaultBookmarksPath(), {star}, error));
        CHECK(std::filesystem::is_regular_file(dir / fsPath("José") / "wormhole-xtrem" / "bookmarks.txt"));
        std::vector<Bookmark> again;
        CHECK(readBookmarks(defaultBookmarksPath(), again, error) && again.size() == 1 && again[0].name == star.name);
    }

    std::filesystem::remove_all(dir);
}

namespace {

// A fake game: it records what the bookmarks target and tell it.
class FakeGame final : public BookmarkHost {
public:
    std::vector<std::string> notices, targets;
    std::vector<Sound> sounds;
    int menusClosed = 0, listsOpened = 0;

    void targetGalaxy(const GalaxyDesc&, const std::string& name) override { targets.push_back("galaxy " + name); }
    void targetStar(const StarId&, const Star&, const dvec3&, double, const std::string& name) override { targets.push_back("star " + name); }
    void targetPlanet(int planetIndex, const std::string& name) override { targets.push_back("planet " + std::to_string(planetIndex) + " " + name); }
    void closeMenu() override { ++menusClosed; }
    void listOpened() override { ++listsOpened; }
    std::string keyName(Action) const override { return "K"; }
    void notify(const std::string& text) override { notices.push_back(text); }
    void sound(Sound s) override { sounds.push_back(s); }
    bool lastTold(const std::string& start) const { return !notices.empty() && notices.back().rfind(start, 0) == 0; }
};

Bookmark placeOf(const StarSystem& system, int planet, const std::string& name) {
    Bookmark b;
    b.name = name;
    b.seed = 42;
    b.star = system.id;
    b.planet = planet;
    return b;
}

// The world of the tests: the Milky Way of universe 42, the ship in Sol.
struct World {
    Universe universe{42};
    Galaxy galaxy{42};
    StarSystem sol = generateSystem(galaxy, kSolStarId, galaxy.generateCell(kSolCell)[0]);

    BookmarkSituation inSol() const {
        BookmarkSituation at;
        at.seed = 42;
        at.universe = &universe;
        at.galaxyModel = &galaxy;
        at.system = &sol;
        at.galLy = kSolGalacticPos;
        at.here = placeOf(sol, -1, "Sol");
        at.inWorld = true;
        return at;
    }
};

}  // namespace

// Adding: this place, or the world the probes locked; never twice; kept in the file at once.
void testAdd(const std::filesystem::path& dir) {
    const World w;
    const std::string path = utf8Path(dir / "bookmarks.txt");
    FakeGame game;
    Bookmarks bookmarks(game);
    bookmarks.useFile(path);
    CHECK(bookmarks.all().empty());
    BookmarkSituation at = w.inSol();
    bookmarks.add(at);
    CHECK(bookmarks.all().size() == 1 && game.lastTold("Bookmarked: Sol") && game.sounds.back() == Sound::Target);
    bookmarks.add(at);
    CHECK(bookmarks.all().size() == 1 && game.lastTold("Already bookmarked: Sol"));
    at.probeLock = placeOf(w.sol, 2, "Earth");
    bookmarks.add(at);
    CHECK(bookmarks.all().size() == 2 && bookmarks.all()[1].planet == 2);
    at.probeLock = placeOf(w.sol, 4, "Jupiter");
    at.onFoot = true;                       // on foot, the probes' choice does not count
    bookmarks.add(at);
    CHECK(bookmarks.all().size() == 2 && game.lastTold("Already bookmarked: Sol"));
    at.probeLock.reset();
    at.here.reset();
    bookmarks.add(at);
    CHECK(game.lastTold("Fly into a star system"));

    // Where they are, and what they make known.
    at = w.inSol();
    CHECK(bookmarks.where(bookmarks.all()[0], at) == "here" && bookmarks.where(bookmarks.all()[1], at) == "this system");
    Bookmark elsewhere = bookmarks.all()[0];
    elsewhere.seed = 7;
    CHECK(bookmarks.where(elsewhere, at) == "universe 7");
    CHECK(bookmarks.marks(42, {0, 0, 0}, kSolStarId, -1) && bookmarks.marks(42, {0, 0, 0}, kSolStarId, 2));
    CHECK(!bookmarks.marks(42, {0, 0, 0}, kSolStarId, 4) && !bookmarks.marks(7, {0, 0, 0}, kSolStarId, -1));

    // The file has them; removing one rewrites it.
    FakeGame other;
    Bookmarks again(other);
    again.useFile(path);
    CHECK(again.all().size() == 2 && again.all()[1].name == "Earth");
    bookmarks.remove(0);
    CHECK(bookmarks.all().size() == 1 && game.lastTold("Bookmark removed: Sol"));
    again.useFile(path);
    CHECK(again.all().size() == 1 && again.all()[0].name == "Earth");

    // A universe holds at most kMaxBookmarks.
    for (uint32_t i = 0; bookmarks.shown(42).size() < kMaxBookmarks; ++i) {
        at.probeLock = placeOf(w.sol, -1, "Star " + std::to_string(i));
        at.probeLock->star.index = 100 + i;
        bookmarks.add(at);
    }
    at.probeLock->star.index = 99;
    bookmarks.add(at);
    CHECK(bookmarks.shown(42).size() == kMaxBookmarks && game.lastTold("Bookmarks full"));
}

// Targeting: another universe and hyperspace refuse; a planet of Sol is targeted at once; a planet of
// another star targets the star, then the planet once its system is entered.
void testTarget() {
    const World w;
    FakeGame game;
    Bookmarks bookmarks(game);
    BookmarkSituation at = w.inSol();
    Bookmark earth = placeOf(w.sol, 2, "Earth");
    earth.seed = 7;
    bookmarks.target(earth, at);
    CHECK(game.targets.empty() && game.lastTold("Earth is in another universe"));
    earth.seed = 42;
    at.normalSpace = false;
    bookmarks.target(earth, at);
    CHECK(game.targets.empty() && game.lastTold("Wait for the end of the jump"));
    at.normalSpace = true;
    bookmarks.target(earth, at);
    CHECK(game.targets.size() == 1 && game.targets[0] == "planet 2 " + w.sol.planets[2].name && game.menusClosed == 1);
    bookmarks.target(placeOf(w.sol, -1, "Sol"), at);
    CHECK(game.targets.size() == 1 && game.lastTold("You are in Sol"));

    // A star near Sol with planets.
    const std::vector<Star> cell = w.galaxy.generateCell(kSolCell);
    std::optional<StarSystem> far;
    for (uint32_t i = 1; i < cell.size() && !far; ++i) {
        StarSystem s = generateSystem(w.galaxy, {kSolCell, i}, cell[i]);
        if (!s.planets.empty()) far = std::move(s);
    }
    CHECK(far.has_value());
    if (!far) return;
    bookmarks.target(placeOf(*far, 0, "Far world"), at);
    CHECK(game.targets.size() == 2 && game.targets[1].rfind("star ", 0) == 0 && game.lastTold("Far world targeted"));
    CHECK(bookmarks.where(placeOf(*far, 0, "Far world"), at).find("ly") != std::string::npos);
    BookmarkSituation there = at;
    there.system = &*far;
    bookmarks.enteredSystem(there);
    CHECK(game.targets.size() == 3 && game.targets[2] == "planet 0 " + far->planets[0].name && game.lastTold("Bookmark: Far world targeted"));
    bookmarks.enteredSystem(there);      // only once
    CHECK(game.targets.size() == 3);

    // Another galaxy: the galaxy, when it exists.
    Bookmark away = placeOf(w.sol, -1, "Away");
    away.galaxy = {1, 0, 0};
    bookmarks.target(away, at);
    if (w.universe.galaxyAt(away.galaxy)) CHECK(game.targets.back().rfind("galaxy ", 0) == 0);
    else CHECK(game.lastTold("This bookmark's galaxy no longer exists"));
}

// The list on the HUD: opened only in a world, the arrow keys go round its rows and keep the chosen
// one in sight, Enter targets or adds, and the mouse finds what was drawn.
void testList() {
    const World w;
    FakeGame game;
    Bookmarks bookmarks(game);
    BookmarkSituation at = w.inSol();
    for (int planet = 0; planet < 4; ++planet) {
        at.probeLock = placeOf(w.sol, planet, "Planet " + std::to_string(planet));
        bookmarks.add(at);
    }
    at.probeLock.reset();
    at.inWorld = false;
    bookmarks.open(at);
    CHECK(!bookmarks.isOpen());
    at.inWorld = true;
    at.hudShown = false;
    bookmarks.open(at);
    CHECK(!bookmarks.isOpen());
    at.hudShown = true;
    bookmarks.open(at);
    CHECK(bookmarks.isOpen() && game.listsOpened == 1);

    // Room for two of the four.
    bookmarks.placed({{}, 2, 4});
    Bookmarks::Window win = bookmarks.window(2, 4);
    CHECK(win.visible == 2 && win.first == 0 && win.item == 0);
    bookmarks.key(Bookmarks::Key::Down, at);
    bookmarks.key(Bookmarks::Key::Down, at);
    win = bookmarks.window(2, 4);
    CHECK(win.item == 2 && win.first == 1);
    bookmarks.key(Bookmarks::Key::Up, at);
    bookmarks.key(Bookmarks::Key::Up, at);
    bookmarks.key(Bookmarks::Key::Up, at);     // round to the last row, which adds this place
    win = bookmarks.window(2, 4);
    CHECK(win.item == 4);
    bookmarks.key(Bookmarks::Key::Enter, at);
    CHECK(bookmarks.all().size() == 5 && game.lastTold("Bookmarked: Sol") && bookmarks.isOpen());
    bookmarks.key(Bookmarks::Key::Down, at);   // round to the first
    bookmarks.key(Bookmarks::Key::Remove, at);
    CHECK(bookmarks.all().size() == 4 && game.lastTold("Bookmark removed: Planet 0"));
    bookmarks.scroll(-1);
    bookmarks.scroll(-1);
    CHECK(bookmarks.window(2, 4).first == 2);
    bookmarks.scroll(1);
    CHECK(bookmarks.window(2, 4).first == 1);
    bookmarks.key(Bookmarks::Key::Enter, at);   // the first row: Planet 1, in this system
    CHECK(!bookmarks.isOpen() && game.targets.back() == "planet 1 " + w.sol.planets[1].name);

    // The mouse: the tab opens the list, Go targets and closes it, x removes.
    bookmarks.placed({{{0, 0, 10, 10, BookmarkHit::Tab, -1}}, -1, 0});
    CHECK(bookmarks.covers(5, 5) && !bookmarks.covers(15, 5));
    CHECK(!bookmarks.click(15, 5, at));
    CHECK(bookmarks.click(5, 5, at) && bookmarks.isOpen());
    bookmarks.placed({{{0, 0, 100, 100, BookmarkHit::Panel, -1}, {0, 20, 50, 10, BookmarkHit::Go, 1}, {60, 20, 10, 10, BookmarkHit::Remove, 0}}, 3, 4});
    CHECK(bookmarks.click(1, 1, at) && bookmarks.isOpen());
    CHECK(bookmarks.click(65, 25, at) && bookmarks.all().size() == 3 && game.lastTold("Bookmark removed: Planet 1"));
    CHECK(bookmarks.click(10, 25, at) && !bookmarks.isOpen() && game.targets.back() == "planet 3 " + w.sol.planets[3].name);
}

int main() {
    testFile();
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / fsPath("wormhole-xtrem-test-bookmark-list");
    std::filesystem::remove_all(dir);
    testAdd(dir);
    testTarget();
    testList();
    std::filesystem::remove_all(dir);
    if (failures == 0) std::printf("bookmarks: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
