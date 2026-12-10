// The bookmarks (game/bookmarks.h) seen from the game: where the ship is, what they ask of it, and
// their panel on the HUD (game/bookmarks_view.h).
#include "game/game.h"

namespace wx {

// ---- Where the ship is -------------------------------------------------------------------------

// The place the ship is at, as a bookmark: the planet it is at (landed, on foot, or within a few
// radii), else the system. None between the stars.
std::optional<Bookmark> Game::placeHere() const {
    if (!inWorld_ || !inSystem_) return std::nullopt;
    Bookmark b;
    b.seed = universe_.seed();
    b.galaxy = frame_.cell;
    b.star = system_.id;
    b.name = system_.name;
    if (nearPlanet_ >= 0) {
        const Planet& p = system_.planets[size_t(nearPlanet_)];
        if (onFoot_ || landed_ || altitudeKm_ < p.radiusKm * 5.0) {
            b.planet = nearPlanet_;
            b.name = planetDisplayName(p);
        }
    }
    return b;
}

Bookmark Game::scanPlace(const ScanResult& r) const {
    Bookmark b;
    b.name = r.sig.place;
    b.seed = universe_.seed();
    b.galaxy = r.sig.key.galaxy;
    b.star = r.sig.key.star;
    b.planet = r.sig.key.planet;
    return b;
}

BookmarkSituation Game::bookmarkSituation() const {
    BookmarkSituation at;
    at.seed = universe_.seed();
    at.universe = &universe_;
    at.galaxy = frame_.cell;
    at.galaxyModel = galaxy_.get();
    at.system = inSystem_ ? &system_ : nullptr;
    at.galLy = gal_;
    at.here = placeHere();
    if (const ScanResult* locked = scanner_.lockedChoice()) at.probeLock = scanPlace(*locked);
    at.inWorld = inWorld_;
    at.onFoot = onFoot_;
    at.normalSpace = hyperdrive_.phase() == Drive::Normal;
    at.hudShown = bookmarkHudShown();
    return at;
}

// ---- What the bookmarks ask of the game --------------------------------------------------------

void Game::BookmarkLink::targetGalaxy(const GalaxyDesc& galaxy, const std::string& name) {
    Target t;
    t.kind = Target::Kind::Galaxy;
    t.galaxy = galaxy;
    t.name = name;
    game_.target_ = t;
}

void Game::BookmarkLink::targetStar(const StarId& id, const Star& star, const dvec3& posLy, double distanceLy, const std::string& name) {
    Target t;
    t.kind = Target::Kind::Star;
    t.star = {id, star, posLy, distanceLy, 0.0};
    t.name = name;
    game_.target_ = t;
}

void Game::BookmarkLink::targetPlanet(int planetIndex, const std::string& name) {
    Target t;
    t.kind = Target::Kind::Planet;
    t.planetIndex = planetIndex;
    t.name = name;
    game_.target_ = t;
}

void Game::BookmarkLink::closeMenu() { game_.closeMenu(); }

// The list shares the right of the screen with the beacons; it and build mode both want Backspace and
// the wheel; and it wants the cursor.
void Game::BookmarkLink::listOpened() {
    game_.net_.setDirectoryOpen(false);
    game_.builder_.stopBuilding();           // the list and build mode both want Backspace and the wheel
    if (game_.mouseLook_) game_.setMouseLook(false);
}

std::string Game::BookmarkLink::keyName(Action action) const { return wx::keyName(game_.settings_.key[int(action)]); }

void Game::BookmarkLink::notify(const std::string& text) { game_.notify(text); }

void Game::BookmarkLink::sound(Sound sound) { game_.synth_->trigger(sound); }

// ---- The game's uses of them -------------------------------------------------------------------

void Game::addBookmark() { bookmarks_.add(bookmarkSituation()); }
void Game::targetPlace(const Bookmark& b) { bookmarks_.target(b, bookmarkSituation()); }
void Game::goToBookmark(size_t index) { bookmarks_.goTo(index, bookmarkSituation()); }
void Game::removeBookmark(size_t index) { bookmarks_.remove(index); }
std::string Game::bookmarkWhere(const Bookmark& b) const { return bookmarks_.where(b, bookmarkSituation()); }

void Game::setBookmarkPanel(bool open) {
    if (open) bookmarks_.open(bookmarkSituation());
    else bookmarks_.close();
}

// The keys of the open list; the others go on to the game, which keeps running.
bool Game::bookmarkPanelKey(int key) {
    Bookmarks::Key k;
    switch (key) {
        case GLFW_KEY_ESCAPE: k = Bookmarks::Key::Close; break;
        case GLFW_KEY_UP: k = Bookmarks::Key::Up; break;
        case GLFW_KEY_DOWN: k = Bookmarks::Key::Down; break;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER: k = Bookmarks::Key::Enter; break;
        case GLFW_KEY_DELETE:
        case GLFW_KEY_BACKSPACE: k = Bookmarks::Key::Remove; break;
        default: return false;
    }
    return bookmarks_.key(k, bookmarkSituation());
}

bool Game::bookmarkHudClick(double x, double y) { return bookmarks_.click(x, y, bookmarkSituation()); }

void Game::pointerPosition(double& x, double& y) const {
    if (opt_.mouseX >= 0 || mouseLook_) {     // a scripted cursor, or the middle of the picture
        x = cursorX_;
        y = cursorY_;
        return;
    }
    x = winCursorX_ * fbW_ / std::max(winW_, 1);
    y = winCursorY_ * fbH_ / std::max(winH_, 1);
}

void Game::drawBookmarkHud(float topRight, float topBottom, float bottomLimit) {
    const HudPointer pointer{!mouseLook_ && !looking_, cursorX_, cursorY_};
    bookmarks_.placed(wx::drawBookmarkHud(*ui_, bookmarks_, bookmarkSituation(), settings_, pointer, float(fbW_), topRight, topBottom, bottomLimit));
}

}  // namespace wx
