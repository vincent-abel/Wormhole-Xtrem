// The menu, its pages and the settings it stores.
#include "game/game.h"

namespace wx {

// ---- The menu (Esc) ----------------------------------------------------------------------------

void Game::openMenu(Menu menu) {
    chatInput_ = false;
    swallowNextChar_ = false;
    if (menu_ == Menu::Closed) {
        // The game stands still behind the menu, and the cursor is free.
        setMouseLook(false);
        looking_ = orbiting_ = leftDown_ = false;
        glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    }
    menu_ = menu;
    menuItem_ = 0;
    rebind_ = -1;
    if (menu == Menu::NewGalaxy) seedText_ = std::to_string(universe_.seed());
    if (menu == Menu::Multiplayer) {
        serverText_ = settings_.server;
        nameText_ = settings_.playerName;
    }
}

void Game::closeMenu() {
    if (!inWorld_) return;      // the title menu stays until the player picks a way into the game
    menu_ = Menu::Closed;
    rebind_ = -1;
    readCursor(window_, lastX_, lastY_);
}

void Game::storeSettings() {
    if (settingsPath_.empty()) return;
    std::string error;
    if (!writeSettings(settingsPath_, settings_, error)) notify("Settings not saved: " + error);
}

// The tutorial: one page per thing to learn, in the order a new player meets them. The keys are the
// player's own, read from the settings, so a key changed in the menu is shown changed here.
std::vector<Game::TutorialPage> Game::tutorialPages() const {
    auto k = [&](Action a) { return keyName(settings_.key[int(a)]); };
    const std::string move = k(Action::Forward) + " " + k(Action::Left) + " " + k(Action::Back) + " " + k(Action::Right);
    return {
        {"1. Welcome",
         {"Wormhole Xtrem is a whole universe to fly through: galaxies, stars, planets,",
          "black holes, and on some worlds a city round a ring gate.",
          "",
          "Play puts you aboard your ship, in your home galaxy.",
          "Esc opens the menu at any time and pauses the game.",
          k(Action::Help) + " shows every control on the screen, " + k(Action::Details) + " the flight details.",
          "These pages show your own keys: change them in Key bindings."}},
        {"2. Flying",
         {move + ": forward, left, back, right.   " + k(Action::Up) + " / " + k(Action::Down) + ": up, down.",
          k(Action::RollLeft) + " / " + k(Action::RollRight) + ": roll.   Hold the right mouse button, or the arrows, to steer.",
          "Mouse wheel: throttle.   " + k(Action::Fast) + ": ten times faster.",
          "The speed follows the distance to the nearest thing: fast in deep space,",
          "a few metres per second near the ground. Nothing goes faster than light.",
          "",
          k(Action::View) + ": chase or cockpit view.   Left button held: look round the ship.",
          k(Action::CameraBack) + ": camera back behind the ship.   " + k(Action::MouseLook) + ": the mouse steers without a button."}},
        {"3. Targets and hyperspace",
         {"Hover a star, planet, nebula or galaxy for its details; click it to target it.",
          k(Action::Jump) + ": jump through hyperspace to the target (straight ahead with no target).",
          k(Action::JumpFurther) + " / " + k(Action::JumpNearer) + ": how far a jump straight ahead goes.",
          k(Action::Abort) + ": abort the jump, or clear the target.",
          "",
          "Fly close to a star to enter its system. There, 0 targets the star",
          "and 1 to 9 its planets: then " + k(Action::Jump) + " takes you there.",
          k(Action::TargetCentre) + ": target the black hole at the centre of the galaxy. Keep your distance."}},
        {"4. Landing and walking",
         {"Rocky, desert, ice, ocean and terran worlds can be landed on.",
          "Fly down slowly; " + k(Action::LevelHorizon) + " levels the ship. It is landed once it rests on flat ground.",
          "",
          "Landed, " + k(Action::Interact) + " leaves the ship. Walk with " + move + ", run with " + k(Action::Fast) + ",",
          "look round with the right mouse button or the arrows.",
          k(Action::CallShip) + " calls the ship to you. Next to it, " + k(Action::Interact) + " boards it again."}},
        {"5. Ring gates",
         {"One world in each region has a ring gate, often inside a city.",
          "Once found, planets and stars show their gate address in their info bubble.",
          "A jump to such a world ends above its city; the cyan City marker leads you down.",
          "",
          "Walk to the console in front of the ring and press " + k(Action::Interact) + ".",
          "It lists the gates nearby. Dial an address of seven signs by clicking",
          "the signs or typing their keys. Each lock closes in turn; at the seventh",
          "the gate opens. Wait for the pool to settle, then walk through it.",
          "Esc closes the console."}},
        {"6. Claiming land and building",
         {"On foot on solid ground, " + k(Action::ClaimParcel) + " claims a parcel round you, away from the gate.",
          "Inside your parcel, " + k(Action::BuildMode) + " starts building: the wheel, 1 to 0 or - and = choose a piece,",
          "Q and R turn it, M changes its material.",
          "Left click places the piece, right click removes the one you aim at.",
          "",
          k(Action::Chat) + " opens the chat. Near a planet, type /claim and a name to give it that name.",
          "Offline, parcels, buildings and names last until you quit; on a server they are kept."}},
        {"7. Playing together",
         {"Multiplayer, in the menu: type the server's address (host, or host:port)",
          "and your name, then Connect. Disconnect lets you go on alone.",
          "",
          k(Action::Chat) + " opens the chat for the players near you; start a line with /g",
          "to speak to everyone. Other players fly and walk where you see them.",
          "On a server, the first to /claim a planet names it, and parcels",
          "and buildings are kept for everyone."}},
        {"8. Scanning with probes",
         {"Until a world is found, its info bubble shows only what a telescope tells: no code,",
          "no civilization, no gate, no city. Going there, a bookmark or the probes find it.",
          k(Action::DScan) + ": the directional scanner lists the raw signatures round the ship:",
          "within 256 light-years between the stars, the worlds of the system inside one.",
          k(Action::Probes) + " launches a formation of probes round the ship, " + k(Action::ProbeScan) + " scans with it.",
          k(Action::ProbeWider) + " widens their radius, " + k(Action::ProbeTighter) + " tightens it.   " + k(Action::ProbeNext) +
              ": centre on the next signature.   " + k(Action::ProbeFormation) + ": 4 or 8 probes.",
          "Centre, tighten, scan again: red, yellow, amber, then green at 100 %.",
          "A locked world is known and targeted: " + k(Action::Jump) + " jumps there, " + k(Action::Bookmark) + " bookmarks it."}},
        {"9. Saving and going further",
         {k(Action::Save) + " saves your position, " + k(Action::Load) + " brings you back to it.",
          "Load the saved position, in the title menu, starts from there.",
          "New galaxy from a seed starts again in another universe: the same seed",
          "always gives the same universe, so you can share one with friends.",
          k(Action::Bookmark) + " bookmarks the system or planet you are at. " + k(Action::BookmarksList) + ", or the BOOKMARKS tab",
          "at the top right, lists them: click one, or Enter, to target it again.",
          "",
          "Other galaxies are visible from afar: hover one, click it and jump.",
          "Enjoy the trip."}},
    };
}

float Game::tutorialBodyHeight() const {
    const ui::Canvas& ui = *ui_;
    size_t most = 0;
    for (const TutorialPage& page : tutorialPages()) most = std::max(most, page.lines.size());
    return ui.lineHeight(ui::Type::Title) + ui.px(12) + float(most) * (ui.lineHeight() + ui.px(4)) + ui.px(20);
}

std::string Game::sharedWith(int action) const {
    std::string others;
    for (int i = 0; i < kActionCount; ++i)
        if (i != action && settings_.key[i] == settings_.key[action]) others += (others.empty() ? "" : ", ") + std::string(actionInfo(Action(i)).label);
    return others;
}

std::vector<Game::MenuRow> Game::menuRows() const {
    auto percent = [](float v) { return fmt("%3d %%", int(std::lround(v * 100.0f))); };
    switch (menu_) {
        case Menu::Main:
            if (!inWorld_)
                return {{"Play", "", RowKind::Button, 0}, {"Multiplayer", settings_.server, RowKind::Button, 0},
                        {"Load the saved position", "", RowKind::Button, 0}, {"New galaxy from a seed", "", RowKind::Button, 0},
                        {"Tutorial", "", RowKind::Button, 0}, {"Audio", "", RowKind::Button, 0}, {"Key bindings", "", RowKind::Button, 0}, {"Quit", "", RowKind::Button, 0}};
            return {{"Resume", "", RowKind::Button, 0}, {"Multiplayer", serverStatus(), RowKind::Button, 0},
                    {"Bookmarks", shownBookmarks().empty() ? std::string() : std::to_string(shownBookmarks().size()), RowKind::Button, 0},
                    {"Tutorial", "", RowKind::Button, 0}, {"Audio", "", RowKind::Button, 0}, {"Key bindings", "", RowKind::Button, 0},
                    {"Save the position", keyName(settings_.key[int(Action::Save)]), RowKind::Button, 0},
                    {"Load the position", keyName(settings_.key[int(Action::Load)]), RowKind::Button, 0},
                    {"New galaxy from a seed", "", RowKind::Button, 0}, {"Quit", "", RowKind::Button, 0}};
        case Menu::Multiplayer: {
            const bool blink = std::fmod(glfwGetTime(), 1.0) < 0.5;
            auto field = [&](const std::string& text, int row) { return text + (menuItem_ == row && blink ? "_" : " "); };
            const bool online = netClient_ != nullptr;
            return {{"Server (address:port)", field(serverText_, 0), RowKind::Text, 0},
                    {"Your name", field(nameText_, 1), RowKind::Text, 0},
                    {online ? "Reconnect" : "Connect", inWorld_ ? serverStatus() : "", RowKind::Button, 0},
                    {"Disconnect", "", RowKind::Button, 0},
                    {"Back", "", RowKind::Button, 0}};
        }
        case Menu::Audio:
            return {{"Master volume", percent(settings_.master), RowKind::Slider, settings_.master},
                    {"Music", percent(settings_.music), RowKind::Slider, settings_.music},
                    {"Effects", percent(settings_.effects), RowKind::Slider, settings_.effects},
                    {"Back", "", RowKind::Button, 0}};
        case Menu::Keys: {
            std::vector<MenuRow> rows;
            for (int i = 0; i < kActionCount; ++i)
                rows.push_back({actionInfo(Action(i)).label, rebind_ == i ? "press a key..." : keyName(settings_.key[i]), RowKind::Key, 0});
            rows.push_back({"Restore the default keys", "", RowKind::Button, 0});
            rows.push_back({"Back", "", RowKind::Button, 0});
            return rows;
        }
        case Menu::Bookmarks: {
            std::vector<MenuRow> rows;
            for (size_t i : shownBookmarks()) rows.push_back({bookmarks_.all()[i].name, bookmarkWhere(bookmarks_.all()[i]), RowKind::Button, 0});
            rows.push_back({"Bookmark this place", keyName(settings_.key[int(Action::Bookmark)]), RowKind::Button, 0});
            rows.push_back({"Back", "", RowKind::Button, 0});
            return rows;
        }
        case Menu::Tutorial: {
            const int pages = int(tutorialPages().size());
            return {{"Next page", fmt("%d / %d", tutorialPage_ + 1, pages), RowKind::Button, 0},
                    {"Previous page", "", RowKind::Button, 0},
                    {"Back", "", RowKind::Button, 0}};
        }
        case Menu::NewGalaxy:
            return {{"Seed", seedText_ + (std::fmod(glfwGetTime(), 1.0) < 0.5 ? "_" : " "), RowKind::Text, 0},
                    {"Pick a seed at random", "", RowKind::Button, 0},
                    {"Start in this galaxy", "", RowKind::Button, 0},
                    {"Back", "", RowKind::Button, 0}};
        default: return {};
    }
}

// Where a row of the open menu is drawn: one column, or two for the long list of keys. The sizes
// follow the scale of the interface, as everything drawn does.
Game::MenuBox Game::menuBox(int row, int count) const {
    const ui::Canvas& ui = *ui_;
    const bool two = twoColumns(count);
    const float rowH = ui.px(two ? 36 : 40);
    const int perColumn = two ? (count + 1) / 2 : count;
    const float width = ui.px(two ? 470 : 540), gap = ui.px(18);
    const int columns = two ? 2 : 1;
    const float body = menu_ == Menu::Tutorial ? tutorialBodyHeight() : 0.0f;
    // The title menu has the name of the game above its panel: its rows start lower.
    const float lower = menu_ == Menu::Main && !inWorld_ ? ui.px(64) : 0.0f;
    const float left = std::round((float(fbW_) - (width * columns + gap * (columns - 1))) / 2),
                top = std::round((float(fbH_) - rowH * perColumn - body) / 2 + ui.px(18) + body + lower);
    return {left + float(row / perColumn) * (width + gap), top + float(row % perColumn) * rowH, width, rowH - ui.px(5)};
}

int Game::menuRowAt(double x, double y) const {
    const int count = int(menuRows().size());
    for (int i = 0; i < count; ++i) {
        const MenuBox b = menuBox(i, count);
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return i;
    }
    return -1;
}

void Game::setVolume(int row, double value) {
    float& level = row == 0 ? settings_.master : (row == 1 ? settings_.music : settings_.effects);
    level = float(clampd(std::round(value * 20.0) / 20.0, 0.0, 1.0));
    storeSettings();
    synth_->trigger(Sound::Click);
}

void Game::menuActivate(int row) {
    const std::vector<MenuRow> rows = menuRows();
    if (row < 0 || row >= int(rows.size())) return;
    synth_->trigger(Sound::Click);
    if (rows[size_t(row)].label == "Back") {
        openMenu(Menu::Main);
        return;
    }
    switch (menu_) {
        case Menu::Main:
            if (!inWorld_) {
                if (row == 0) { startWorld(); closeMenu(); }
                else if (row == 1) openMenu(Menu::Multiplayer);
                else if (row == 2) { startWorld(); closeMenu(); loadGame(); }
                else if (row == 3) openMenu(Menu::NewGalaxy);
                else if (row == 4) openMenu(Menu::Tutorial);
                else if (row == 5) openMenu(Menu::Audio);
                else if (row == 6) openMenu(Menu::Keys);
                else if (row == 7) glfwSetWindowShouldClose(window_, GLFW_TRUE);
                break;
            }
            {
                const std::string& label = rows[size_t(row)].label;
                if (label == "Resume") closeMenu();
                else if (label == "Multiplayer") openMenu(Menu::Multiplayer);
                else if (label == "Bookmarks") openMenu(Menu::Bookmarks);
                else if (label == "Tutorial") openMenu(Menu::Tutorial);
                else if (label == "Audio") openMenu(Menu::Audio);
                else if (label == "Key bindings") openMenu(Menu::Keys);
                else if (label == "Save the position") { closeMenu(); saveGame(); }
                else if (label == "Load the position") { closeMenu(); loadGame(); }
                else if (label == "New galaxy from a seed") openMenu(Menu::NewGalaxy);
                else if (label == "Quit") glfwSetWindowShouldClose(window_, GLFW_TRUE);
            }
            break;
        case Menu::Bookmarks:
        {
            const std::vector<size_t> shown = shownBookmarks();
            if (row < int(shown.size())) goToBookmark(shown[size_t(row)]);
            else addBookmark();
            break;
        }
        case Menu::Multiplayer:
            if (row == 2) {
                settings_.server = serverText_;
                settings_.playerName = nameText_.empty() ? std::string("Pilot") : nameText_;
                storeSettings();
                startWorld();
                closeMenu();
                connectToServer();
            } else if (row == 3) {
                disconnectFromServer();
            }
            break;
        case Menu::Tutorial: {
            const int pages = int(tutorialPages().size());
            if (row == 0) tutorialPage_ = std::min(tutorialPage_ + 1, pages - 1);
            else if (row == 1) tutorialPage_ = std::max(tutorialPage_ - 1, 0);
            break;
        }
        case Menu::Keys:
            if (row < kActionCount) rebind_ = row;
            else {
                const Settings defaults;
                for (int i = 0; i < kActionCount; ++i) settings_.key[i] = defaults.key[i];
                storeSettings();
            }
            break;
        case Menu::NewGalaxy:
            if (row == 1) {
                std::random_device random;
                seedText_ = std::to_string(uint64_t(random()) % 1000000ull * 1000000ull + uint64_t(random()) % 1000000ull);
            } else if (row == 2 && !seedText_.empty()) {
                const uint64_t seed = std::strtoull(seedText_.c_str(), nullptr, 10);
                startWorld();
                closeMenu();
                newUniverse(seed);
            }
            break;
        default: break;
    }
}

void Game::menuKey(int key) {
    const int count = int(menuRows().size());
    if (rebind_ >= 0) {
        // The next key pressed becomes the action's key; Esc leaves it as it was. The digits and
        // Backspace have their own work and cannot be taken.
        if (key != GLFW_KEY_ESCAPE && !(key >= GLFW_KEY_0 && key <= GLFW_KEY_9) && key != GLFW_KEY_BACKSPACE) {
            settings_.key[rebind_] = key;
            storeSettings();
        }
        rebind_ = -1;
        return;
    }
    if (menu_ == Menu::Multiplayer && menuItem_ <= 1 && key == GLFW_KEY_BACKSPACE) {
        std::string& field = menuItem_ == 0 ? serverText_ : nameText_;
        if (!field.empty()) field.pop_back();
        return;
    }
    if (menu_ == Menu::NewGalaxy) {
        const int digit = key >= GLFW_KEY_0 && key <= GLFW_KEY_9 ? key - GLFW_KEY_0 : (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_9 ? key - GLFW_KEY_KP_0 : -1);
        if (digit >= 0 && seedText_.size() < 19) {
            seedText_ += char('0' + digit);
            return;
        }
        if (key == GLFW_KEY_BACKSPACE && !seedText_.empty()) {
            seedText_.pop_back();
            return;
        }
    }
    if (menu_ == Menu::Tutorial && (key == GLFW_KEY_LEFT || key == GLFW_KEY_RIGHT)) {
        const int pages = int(tutorialPages().size());
        tutorialPage_ = std::clamp(tutorialPage_ + (key == GLFW_KEY_RIGHT ? 1 : -1), 0, pages - 1);
        synth_->trigger(Sound::Click);
        return;
    }
    if (menu_ == Menu::Bookmarks && (key == GLFW_KEY_DELETE || key == GLFW_KEY_BACKSPACE) && menuItem_ < int(shownBookmarks().size())) {
        removeBookmark(shownBookmarks()[size_t(menuItem_)]);
        menuItem_ = std::min(menuItem_, int(menuRows().size()) - 1);
        return;
    }
    const int perColumn = twoColumns(count) ? (count + 1) / 2 : count;
    switch (key) {
        case GLFW_KEY_ESCAPE: if (menu_ == Menu::Main) closeMenu(); else openMenu(Menu::Main); break;
        case GLFW_KEY_TAB: menuItem_ = (menuItem_ + 1) % count; break;
        case GLFW_KEY_UP: menuItem_ = (menuItem_ + count - 1) % count; break;
        case GLFW_KEY_DOWN: menuItem_ = (menuItem_ + 1) % count; break;
        case GLFW_KEY_LEFT:
        case GLFW_KEY_RIGHT:
            if (menu_ == Menu::Audio && menuItem_ < 3) {
                const float level = menuItem_ == 0 ? settings_.master : (menuItem_ == 1 ? settings_.music : settings_.effects);
                setVolume(menuItem_, double(level) + (key == GLFW_KEY_LEFT ? -0.05 : 0.05));
            } else if (twoColumns(count)) {
                menuItem_ = std::min(count - 1, (menuItem_ + perColumn) % (2 * perColumn));
            }
            break;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:
        case GLFW_KEY_SPACE:
            if (menu_ == Menu::Multiplayer && menuItem_ <= 1 && key == GLFW_KEY_SPACE) break;   // typed, not a click
            menuActivate(menuItem_ == 0 && menu_ == Menu::NewGalaxy ? 2 : (menu_ == Menu::Multiplayer && menuItem_ <= 1 ? 2 : menuItem_));
            break;
        default: break;
    }
}

// A click in the open menu: on a slider it sets the level where it lands, elsewhere it activates the row.
void Game::menuClick() {
    const int row = menuRowAt(cursorX_, cursorY_);
    if (row < 0) return;
    menuItem_ = row;
    const std::vector<MenuRow> rows = menuRows();
    if (rows[size_t(row)].kind == RowKind::Slider) {
        const MenuBox b = menuBox(row, int(rows.size()));
        setVolume(row, (cursorX_ - (b.x + b.w * 0.42)) / (b.w * 0.38));
    } else {
        menuActivate(row);
    }
}

// While the menu is open the game does not read the mouse: only where the cursor is.
void Game::menuPointer() {
    if (opt_.mouseX < 0) {
        const double cx = winCursorX_ * fbW_ / std::max(winW_, 1), cy = winCursorY_ * fbH_ / std::max(winH_, 1);
        if (cx != cursorX_ || cy != cursorY_) {
            cursorX_ = cx;
            cursorY_ = cy;
            const int row = menuRowAt(cx, cy);
            if (row >= 0 && rebind_ < 0) menuItem_ = row;
        }
    }
    lastX_ = winCursorX_;
    lastY_ = winCursorY_;
}

void Game::drawMenu() {
    TextRenderer& t = *text_;
    ui::Canvas& ui = *ui_;
    using ui::Align;
    using ui::Tone;
    using ui::Type;
    const float W = float(fbW_), H = float(fbH_), lh = ui.lineHeight();
    const bool titleMenu = menu_ == Menu::Main && !inWorld_;
    const std::vector<MenuRow> rows = menuRows();
    const int count = int(rows.size());
    const MenuBox first = menuBox(0, count), last = menuBox(count - 1, count);
    const char* titles[] = {"", "WORMHOLE XTREM  -  PAUSED", "AUDIO", "KEY BINDINGS", "NEW GALAXY", "MULTIPLAYER", "TUTORIAL", "BOOKMARKS"};
    const std::string title = titleMenu ? "WORMHOLE XTREM" : titles[int(menu_)];
    std::string hint = "Arrows or mouse: choose    Enter or click: select    Esc: back";
    if (menu_ == Menu::Audio) hint = "Left / Right or click on the bar: change the level    Esc: back";
    if (menu_ == Menu::Keys) {
        hint = rebind_ >= 0 ? "Press the new key    Esc: keep the old one" : "Enter or click: change a key    Esc: back";
        // A key on several actions does all of them: shown in amber, and named for the chosen row.
        if (rebind_ < 0 && menuItem_ < kActionCount) {
            const std::string others = sharedWith(menuItem_);
            if (!others.empty()) hint = keyName(settings_.key[menuItem_]) + " also does: " + others;
        }
    }
    if (menu_ == Menu::NewGalaxy) hint = "Type the digits of a seed    Enter: start    Esc: back";
    if (menu_ == Menu::Multiplayer) hint = "Type in the fields    Tab: next    Enter: connect    Esc: back";
    if (titleMenu) hint = "Arrows or mouse: choose    Enter or click: select";
    if (menu_ == Menu::Tutorial) hint = "Left / Right: turn the page    Enter or click: select    Esc: back";
    if (menu_ == Menu::Bookmarks) hint = "Enter or click: target it    Delete: remove it    Esc: back";

    // The panel holds the rows, the page of the tutorial above them and the hint under them.
    const float pad = ui.px(26);
    float panelW = std::max(last.x + last.w + pad - (first.x - pad), ui.hintsWidth(hint) + 2 * pad);
    const float body = menu_ == Menu::Tutorial ? tutorialBodyHeight() : 0.0f;
    std::vector<TutorialPage> pages;
    if (menu_ == Menu::Tutorial) {
        pages = tutorialPages();
        for (const std::string& line : pages[size_t(tutorialPage_)].lines) panelW = std::max(panelW, ui.textWidth(line) + 2 * pad + ui.px(12));
    }
    const float panelX = std::round((W - panelW) / 2);
    float bottom = first.y;
    for (int i = 0; i < count; ++i) bottom = std::max(bottom, menuBox(i, count).y + menuBox(i, count).h);
    const float head = titleMenu ? ui.px(22) : ui.windowHeader() + ui.px(16);
    const float panelY = first.y - body - head;
    const ui::Rect panel{panelX, panelY, panelW, bottom + ui.px(18) + ui.lineHeight(Type::Small) + ui.px(20) - panelY};

    if (inWorld_) {
        ui.scrim(0.62f);
    } else {
        // Nothing of the galaxy exists yet: a great faint ring turns slowly behind the menu.
        const float cx = W / 2, cy = H / 2, radius = H * 0.44f, turn = float(std::fmod(uiClock_ * 0.03, 6.2831853));
        t.circle(cx, cy, radius, ui.px(30), ui.tone(Tone::Accent, 0.030f));
        t.circle(cx, cy, radius + ui.px(17), std::max(1.25f, 1.5f * ui.scale()), ui.tone(Tone::Accent, 0.16f));
        t.circle(cx, cy, radius - ui.px(17), std::max(1.25f, 1.5f * ui.scale()), ui.tone(Tone::Accent, 0.10f));
        for (int i = 0; i < 36; ++i) {
            const float a = turn + float(i) * 6.2831853f / 36.0f;
            t.arc(cx, cy, radius, a, a + 0.085f, ui.px(10), ui.tone(Tone::Accent, i % 4 == 0 ? 0.16f : 0.06f));
        }
    }
    if (titleMenu) {
        // The name of the game, with the ring that gives it, above the panel.
        const float nameY = panelY - ui.px(26) - ui.lineHeight(Type::Display), mark = ui.px(58);
        ui.icon(ui::Icon::Gate, W / 2, nameY - ui.px(18) - mark * 0.5f, mark, ui.tone(Tone::Accent));
        ui.text(W / 2, nameY, title, Type::Display, ui.tone(Tone::Text), Align::Centre);
        ui.panel(panel, 0.90f, true);
    } else {
        // "NAME  -  STATE" gives the panel its title and a note at the right of its bar.
        const size_t dash = title.find("  -  ");
        ui.window(panel, title.substr(0, dash), dash == std::string::npos ? std::string() : title.substr(dash + 5));
    }
    if (menu_ == Menu::Tutorial) {
        // The page: its heading, then its lines, left-aligned in the panel.
        const TutorialPage& page = pages[size_t(tutorialPage_)];
        float y = panelY + head;
        ui.text(panelX + pad, y, page.heading, Type::Title, ui.tone(Tone::Text));
        y += ui.lineHeight(Type::Title) + ui.px(12);
        for (const std::string& line : page.lines) {
            ui.text(panelX + pad, y, line, Type::Body, ui.tone(Tone::Text, 0.86f));
            y += lh + ui.px(4);
        }
    }
    for (int i = 0; i < count; ++i) {
        const MenuBox b = menuBox(i, count);
        const MenuRow& row = rows[size_t(i)];
        const bool chosen = i == menuItem_;
        const ui::Rect r{b.x, b.y, b.w, b.h};
        if (row.kind == RowKind::Text) {
            // A field to type in: its text starts at the left of a darker box, so the cursor does not make it jump.
            ui.button(r, row.label, "", chosen);
            const float fx = std::round(b.x + b.w * 0.44f), fy = b.y + ui.px(4), fw = b.x + b.w - ui.px(8) - fx, fh = b.h - 2 * ui.px(4);
            t.box(fx, fy, fw, fh, {ui.px(2), 0}, {0.0f, 0.02f, 0.04f, 0.60f}, {0.0f, 0.02f, 0.04f, 0.60f});
            t.boxOutline(fx, fy, fw, fh, {ui.px(2), 0}, 1.0f, ui.tone(Tone::Accent, chosen ? 0.70f : 0.22f));
            ui.text(fx + ui.px(10), b.y + std::round((b.h - lh) / 2), row.value, Type::Body, ui.tone(Tone::Text));
            continue;
        }
        const bool alert = menu_ == Menu::Keys && (rebind_ == i || (i < kActionCount && !sharedWith(i).empty()));
        ui.button(r, row.label, row.value, chosen, alert ? Tone::Warn : Tone::Accent, row.kind == RowKind::Key);
        if (row.kind == RowKind::Slider) ui.slider({b.x + b.w * 0.42f, b.y, b.w * 0.38f, b.h}, float(row.fraction), chosen);
    }
    ui.hints(W / 2, bottom + ui.px(18), hint, Align::Centre);
    t.flush(fbW_, fbH_);
}

// A new universe from a seed: the ship starts in its home galaxy, where it starts a new game.
void Game::newUniverse(uint64_t seed) {
    SaveGame s;
    s.seed = seed;
    const double radius = Universe(seed).home().params.radius;
    s.gal = {radius * (26.0 / 60.0), 20.0, radius * 0.005};
    s.rot = quatLookAt(dvec3(-1, 0, 0), dvec3(0, 1, 0));
    s.throttle = throttle_;
    s.exposure = 1.0;
    s.chaseView = chaseView_;
    s.clock = clock_;       // the hour goes on
    std::string error;
    if (applySave(s, error)) notify(fmt("New galaxy  -  seed %llu", static_cast<unsigned long long>(seed)));
    else notify("No galaxy: " + error);
}

}  // namespace wx
