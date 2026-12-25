// The menu (game/menu.h) on the game's side: what it is told of the game, what it asks the game to
// do, and the pointer and the drawing it is given.
#include "game/game.h"

namespace wx {

void Game::openMenu(MenuPage page) {
    net_.closeChat();
    swallowNextChar_ = false;
    if (!menu_.isOpen()) {
        // The game stands still behind the menu, and the cursor is free.
        setMouseLook(false);
        looking_ = orbiting_ = leftDown_ = false;
        glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    }
    menu_.open(page, menuSituation());
}

void Game::closeMenu() {
    if (!inWorld_) return;      // the title menu stays until the player picks a way into the game
    menu_.close();
    readCursor(window_, lastX_, lastY_);
}

MenuSituation Game::menuSituation() const {
    MenuSituation at;
    at.inWorld = inWorld_;
    at.online = net_.active();
    at.seed = universe_.seed();
    at.time = glfwGetTime();
    if (training_.active()) at.lesson = int(training_.lesson());
    if (inWorld_) {
        at.serverStatus = net_.status();
        const bool listed = menu_.page() == MenuPage::Bookmarks;
        for (size_t i : shownBookmarks()) at.bookmarks.push_back({bookmarks_.all()[i].name, listed ? bookmarkWhere(bookmarks_.all()[i]) : std::string()});
    }
    return at;
}

void Game::carryOut(const MenuResult& result) {
    if (result.click) synth_->trigger(Sound::Click);
    if (!result.notice.empty()) notify(result.notice);
    switch (result.command) {
        case MenuCommand::None: break;
        case MenuCommand::Close: closeMenu(); break;
        case MenuCommand::Play:
            startWorld();
            closeMenu();
            break;
        case MenuCommand::PlayLostEarth:
            opt_.lostEarth = true;
            startWorld();
            closeMenu();
            break;
        case MenuCommand::PlaySaved:
            startWorld();
            closeMenu();
            loadGame();
            break;
        case MenuCommand::Quit: glfwSetWindowShouldClose(window_, GLFW_TRUE); break;
        case MenuCommand::SavePosition:
            closeMenu();
            saveGame();
            break;
        case MenuCommand::LoadPosition:
            closeMenu();
            loadGame();
            break;
        case MenuCommand::GoToBookmark: goToBookmark(shownBookmarks()[result.bookmark]); break;
        case MenuCommand::AddBookmark: addBookmark(); break;
        case MenuCommand::RemoveBookmark: removeBookmark(shownBookmarks()[result.bookmark]); break;
        case MenuCommand::Connect:
            startWorld();
            closeMenu();
            connectToServer();
            break;
        case MenuCommand::Disconnect: disconnectFromServer(); break;
        case MenuCommand::StartLesson: startLesson(Lesson(result.lesson)); break;
        case MenuCommand::LeaveTutorial:
            closeMenu();
            endTutorial();
            break;
        case MenuCommand::NewUniverse:
            startWorld();
            closeMenu();
            newUniverse(result.seed);
            break;
        case MenuCommand::ShipChanged: shipDesign_ = settings_.ship; break;
    }
}

void Game::menuKey(int key) { carryOut(menu_.key(key, menuSituation())); }

// A click in the open menu: on a slider it sets the level where it lands, elsewhere it activates the row.
void Game::menuClick() {
    const MenuSituation at = menuSituation();
    const int row = menuRowAt(*ui_, menu_, at, cursorX_, cursorY_, fbW_, fbH_);
    if (row < 0) return;
    const MenuBox b = menuBox(*ui_, menu_, at, row, int(menu_.rows(at).size()), fbW_, fbH_);
    carryOut(menu_.click(row, (cursorX_ - (b.x + b.w * 0.42)) / (b.w * 0.38), at));
}

// While the menu is open the game does not read the mouse: only where the cursor is.
void Game::menuPointer() {
    if (opt_.mouseX < 0) {
        const double cx = winCursorX_ * fbW_ / std::max(winW_, 1), cy = winCursorY_ * fbH_ / std::max(winH_, 1);
        if (cx != cursorX_ || cy != cursorY_) {
            cursorX_ = cx;
            cursorY_ = cy;
            menu_.hover(menuRowAt(*ui_, menu_, menuSituation(), cx, cy, fbW_, fbH_));
        }
    }
    lastX_ = winCursorX_;
    lastY_ = winCursorY_;
}

void Game::drawMenu() { wx::drawMenu(*ui_, menu_, menuSituation(), fbW_, fbH_, uiClock_); }

// A new universe from a seed: the ship starts in its home galaxy, where it starts a new game.
void Game::newUniverse(uint64_t seed) {
    endTutorial();
    SaveGame s;
    s.seed = seed;
    const double radius = Universe(seed).home().params.radius;
    s.gal = {radius * (26.0 / 60.0), 20.0, radius * 0.005};
    s.rot = quatLookAt(dvec3(-1, 0, 0), dvec3(0, 1, 0));
    s.throttle = throttle_;
    s.exposure = 1.0;
    s.chaseView = chaseView_;
    s.clock = clock_.now();       // the hour goes on
    std::string error;
    if (applySave(s, error)) notify(fmt("New galaxy  -  seed %llu", static_cast<unsigned long long>(seed)));
    else notify("No galaxy: " + error);
}

}  // namespace wx
