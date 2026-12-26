// The menu on its own: its pages, the keys and clicks it takes, and the settings it stores.
#include "game/menu.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <random>

#include "core/format.h"
#include "core/math.h"
#include "game/training.h"

namespace wx {

namespace {

// GLFW key codes used here (GLFW/glfw3.h): digits are their ASCII codes.
constexpr int kSpace = 32, kDigit0 = 48, kDigit9 = 57, kEscape = 256, kEnter = 257, kTab = 258, kBackspace = 259,
              kDelete = 261, kRight = 262, kLeft = 263, kDown = 264, kUp = 265, kKeypad0 = 320, kKeypad9 = 329,
              kKeypadEnter = 335;

}  // namespace

std::vector<GuidePage> guidePages(const Settings& settings) {
    auto k = [&](Action a) { return keyName(settings.key[int(a)]); };
    const std::string move = k(Action::Forward) + " " + k(Action::Left) + " " + k(Action::Back) + " " + k(Action::Right);
    return {
        {"1. Welcome",
         {"Relays of Dawn is a whole universe to fly through: galaxies, stars, planets,",
          "black holes, and on some worlds a city round a ring gate.",
          "",
          "Play puts you aboard your ship, in your home galaxy. The lessons of the tutorial",
          "have you do all of this yourself, away from your own game.",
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
         {"One world in each region has a ring gate, often inside a city. Few of them are lit.",
          "Once found, planets and stars show their gate address in their info bubble.",
          "A jump to such a world ends above its city; the cyan City marker leads you down.",
          "",
          "Walk to the console in front of the ring and press " + k(Action::Interact) + ".",
          "It lists the gates you have found. Dial an address of seven signs by clicking",
          "the signs or typing their keys. Each lock closes in turn; at the seventh",
          "the gate opens. Wait for the pool to settle, then walk through it.",
          "Esc closes the console."}},
        {"6. Fuel, cores and materials",
         {"A jump takes 1 unit of fuel, and 1 more for every 10 light-years. The tank holds 100.",
          "To fill it: land near a living city, land on an ice world, or skim a gas giant slowly.",
          "With too little left to reach any star, " + k(Action::Jump) + " uses the emergency coil, free but slow:",
          "to the planet or the star you target within 10 light-years, else to the nearest star.",
          "Crossing a lit gate costs nothing.",
          "",
          "Most gates are dormant. Energy cores lie on the worlds of their system: scan it",
          "with the probes, land, and pick them up with " + k(Action::Interact) + ". Set three at the console",
          "and the gate wakes for good. A lit gate reaches any other, a dormant one only receives.",
          "Hold " + k(Action::Interact) + " at a deposit to mine the materials that building takes."}},
        {"7. Claiming land and building",
         {"On foot on solid ground, " + k(Action::ClaimParcel) + " claims a parcel round you, away from the gate.",
          "Inside your parcel, " + k(Action::BuildMode) + " starts building: the wheel, 1 to 0 or - and = choose a piece,",
          "Q and R turn it, M changes its material, Y changes the outpost style.",
          "Left click places the piece, right click removes the one you aim at.",
          "",
          k(Action::Chat) + " opens the chat. Near a planet, type /claim and a name to give it that name.",
          "Each piece takes materials; removing it gives half of them back. Bases are kept."}},
        {"8. Playing together",
         {"Multiplayer, in the menu: type the server's address (host, or host:port)",
          "and your name, then Connect. Disconnect lets you go on alone.",
          "",
          k(Action::Chat) + " opens the chat for the players near you; start a line with /g",
          "to speak to everyone. Other players fly and walk where you see them.",
          "On a server, the first to /claim a planet names it, and parcels",
          "and buildings are kept for everyone."}},
        {"9. Scanning with probes",
         {"Until a world is found, its info bubble shows only what a telescope tells: no code,",
          "no civilization, no gate, no city. Going there, a bookmark or the probes find it.",
          k(Action::DScan) + ": the directional scanner lists the raw signatures round the ship:",
          "within 256 light-years between the stars, the worlds of the system inside one.",
          k(Action::Probes) + " launches a formation of probes round the ship, " + k(Action::ProbeScan) + " scans with it.",
          k(Action::ProbeWider) + " widens their radius, " + k(Action::ProbeTighter) + " tightens it.   " + k(Action::ProbeNext) +
              ": centre on the next signature.   " + k(Action::ProbeFormation) + ": 4 or 8 probes.",
          "Centre, tighten, scan again: red, yellow, amber, then green at 100 %.",
          "A locked world is known and targeted: " + k(Action::Jump) + " jumps there, " + k(Action::NameWorld) + " names it."}},
        {"10. Saving and going further",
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

bool Menu::keepSettingsIn(const std::string& path) {
    settingsPath_ = path;
    if (path.empty()) return true;
    std::string error;
    return readSettings(path, settings_, error);
}

void Menu::store(MenuResult& result) {
    if (settingsPath_.empty()) return;
    std::string error;
    if (!writeSettings(settingsPath_, settings_, error)) result.notice = "Settings not saved: " + error;
}

void Menu::open(MenuPage page, const MenuSituation& at) {
    page_ = page;
    item_ = 0;
    rebind_ = -1;
    if (page == MenuPage::NewGalaxy) seedText_ = std::to_string(at.seed);
    if (page == MenuPage::Multiplayer) {
        serverText_ = settings_.server;
        nameText_ = settings_.playerName;
    }
}

void Menu::close() {
    page_ = MenuPage::Closed;
    rebind_ = -1;
}

void Menu::setGuidePage(int page) {
    const int pages = int(guidePages(settings_).size());
    guidePage_ = std::clamp(page, 0, pages - 1);
}

std::string Menu::sharedWith(int action) const {
    std::string others;
    for (int i = 0; i < kActionCount; ++i)
        if (i != action && settings_.key[i] == settings_.key[action]) others += (others.empty() ? "" : ", ") + std::string(actionInfo(Action(i)).label);
    return others;
}

std::vector<MenuRow> Menu::rows(const MenuSituation& at) const {
    using Kind = MenuRow::Kind;
    auto percent = [](float v) { return fmt("%3d %%", int(std::lround(v * 100.0f))); };
    switch (page_) {
        case MenuPage::Main:
            if (!at.inWorld)
                return {{"Play", "", Kind::Button, 0}, {"Find Earth (Lost)", "", Kind::Button, 0},
                        {"Multiplayer", settings_.server, Kind::Button, 0},
                        {"Load the saved position", "", Kind::Button, 0}, {"New galaxy from a seed", "", Kind::Button, 0},
                        {"Tutorial", "", Kind::Button, 0}, {"Ship", shipDesignLabel(settings_.ship), Kind::Button, 0}, {"Audio", "", Kind::Button, 0},
                        {"Key bindings", "", Kind::Button, 0}, {"Quit", "", Kind::Button, 0}};
            return {{"Resume", "", Kind::Button, 0}, {"Multiplayer", at.serverStatus, Kind::Button, 0},
                    {"Bookmarks", at.bookmarks.empty() ? std::string() : std::to_string(at.bookmarks.size()), Kind::Button, 0},
                    {"Tutorial", "", Kind::Button, 0}, {"Ship", shipDesignLabel(settings_.ship), Kind::Button, 0},
                    {"Audio", "", Kind::Button, 0}, {"Key bindings", "", Kind::Button, 0},
                    {"Save the position", keyName(settings_.key[int(Action::Save)]), Kind::Button, 0},
                    {"Load the position", keyName(settings_.key[int(Action::Load)]), Kind::Button, 0},
                    {"New galaxy from a seed", "", Kind::Button, 0}, {"Quit", "", Kind::Button, 0}};
        case MenuPage::Multiplayer: {
            const bool blink = std::fmod(at.time, 1.0) < 0.5;
            auto field = [&](const std::string& text, int row) { return text + (item_ == row && blink ? "_" : " "); };
            return {{"Server (address:port)", field(serverText_, 0), Kind::Text, 0},
                    {"Your name", field(nameText_, 1), Kind::Text, 0},
                    {at.online ? "Reconnect" : "Connect", at.inWorld ? at.serverStatus : "", Kind::Button, 0},
                    {"Disconnect", "", Kind::Button, 0},
                    {"Back", "", Kind::Button, 0}};
        }
        case MenuPage::Audio:
            return {{"Master volume", percent(settings_.master), Kind::Slider, settings_.master},
                    {"Music", percent(settings_.music), Kind::Slider, settings_.music},
                    {"Effects", percent(settings_.effects), Kind::Slider, settings_.effects},
                    {"Back", "", Kind::Button, 0}};
        case MenuPage::Keys: {
            std::vector<MenuRow> rows;
            for (int i = 0; i < kActionCount; ++i)
                rows.push_back({actionInfo(Action(i)).label, rebind_ == i ? "press a key..." : keyName(settings_.key[i]), Kind::Key, 0});
            rows.push_back({"Restore the default keys", "", Kind::Button, 0});
            rows.push_back({"Back", "", Kind::Button, 0});
            return rows;
        }
        case MenuPage::Bookmarks: {
            std::vector<MenuRow> rows;
            for (const MenuSituation::Bookmark& b : at.bookmarks) rows.push_back({b.name, b.where, Kind::Button, 0});
            rows.push_back({"Bookmark this place", keyName(settings_.key[int(Action::Bookmark)]), Kind::Button, 0});
            rows.push_back({"Back", "", Kind::Button, 0});
            return rows;
        }
        case MenuPage::Tutorial: {
            std::vector<MenuRow> rows;
            for (int i = 0; i < kLessonCount; ++i)
                rows.push_back({fmt("%d. %s", i + 1, lessonTitle(Lesson(i))), at.lesson == i ? "start again" : lessonAbout(Lesson(i)), Kind::Button, 0});
            if (at.lesson >= 0) rows.push_back({"Leave the tutorial", "back to your game", Kind::Button, 0});
            rows.push_back({"The guide", "to read", Kind::Button, 0});
            rows.push_back({"Back", "", Kind::Button, 0});
            return rows;
        }
        case MenuPage::Guide: {
            const int pages = int(guidePages(settings_).size());
            return {{"Next page", fmt("%d / %d", guidePage_ + 1, pages), Kind::Button, 0},
                    {"Previous page", "", Kind::Button, 0},
                    {"Back", "", Kind::Button, 0}};
        }
        case MenuPage::NewGalaxy:
            return {{"Seed", seedText_ + (std::fmod(at.time, 1.0) < 0.5 ? "_" : " "), Kind::Text, 0},
                    {"Pick a seed at random", "", Kind::Button, 0},
                    {"Start in this galaxy", "", Kind::Button, 0},
                    {"Back", "", Kind::Button, 0}};
        default: return {};
    }
}

void Menu::setVolume(int row, double value, MenuResult& result) {
    float& level = row == 0 ? settings_.master : (row == 1 ? settings_.music : settings_.effects);
    level = float(clampd(std::round(value * 20.0) / 20.0, 0.0, 1.0));
    store(result);
    result.click = true;
}

MenuResult Menu::activate(int row, const MenuSituation& at) {
    MenuResult result;
    const std::vector<MenuRow> rows = this->rows(at);
    if (row < 0 || row >= int(rows.size())) return result;
    result.click = true;
    if (rows[size_t(row)].label == "Back") {
        open(page_ == MenuPage::Guide ? MenuPage::Tutorial : MenuPage::Main, at);
        return result;
    }
    switch (page_) {
        case MenuPage::Main: {
            const std::string& label = rows[size_t(row)].label;
            if (label == "Play") result.command = MenuCommand::Play;
            else if (label == "Find Earth (Lost)") result.command = MenuCommand::PlayLostEarth;
            else if (label == "Load the saved position") result.command = MenuCommand::PlaySaved;
            else if (label == "Resume") result.command = MenuCommand::Close;
            else if (label == "Multiplayer") open(MenuPage::Multiplayer, at);
            else if (label == "Bookmarks") open(MenuPage::Bookmarks, at);
            else if (label == "Tutorial") open(MenuPage::Tutorial, at);
            else if (label == "Ship") {
                // The next design, kept at once and shown at once.
                settings_.ship = ShipDesign((int(settings_.ship) + 1) % kShipDesignCount);
                store(result);
                result.command = MenuCommand::ShipChanged;
            } else if (label == "Audio") open(MenuPage::Audio, at);
            else if (label == "Key bindings") open(MenuPage::Keys, at);
            else if (label == "Save the position") result.command = MenuCommand::SavePosition;
            else if (label == "Load the position") result.command = MenuCommand::LoadPosition;
            else if (label == "New galaxy from a seed") open(MenuPage::NewGalaxy, at);
            else if (label == "Quit") result.command = MenuCommand::Quit;
            break;
        }
        case MenuPage::Bookmarks:
            if (row < int(at.bookmarks.size())) {
                result.command = MenuCommand::GoToBookmark;
                result.bookmark = size_t(row);
            } else {
                result.command = MenuCommand::AddBookmark;
            }
            break;
        case MenuPage::Multiplayer:
            if (row == 2) {
                settings_.server = serverText_;
                settings_.playerName = nameText_.empty() ? std::string("Pilot") : nameText_;
                store(result);
                result.command = MenuCommand::Connect;
            } else if (row == 3) {
                result.command = MenuCommand::Disconnect;
            }
            break;
        case MenuPage::Tutorial:
            if (row < kLessonCount) {
                result.command = MenuCommand::StartLesson;
                result.lesson = row;
            } else if (rows[size_t(row)].label == "The guide") {
                open(MenuPage::Guide, at);
            } else {
                result.command = MenuCommand::LeaveTutorial;
            }
            break;
        case MenuPage::Guide: {
            const int pages = int(guidePages(settings_).size());
            if (row == 0) guidePage_ = std::min(guidePage_ + 1, pages - 1);
            else if (row == 1) guidePage_ = std::max(guidePage_ - 1, 0);
            break;
        }
        case MenuPage::Keys:
            if (row < kActionCount) rebind_ = row;
            else {
                const Settings defaults;
                for (int i = 0; i < kActionCount; ++i) settings_.key[i] = defaults.key[i];
                store(result);
            }
            break;
        case MenuPage::NewGalaxy:
            if (row == 1) {
                std::random_device random;
                seedText_ = std::to_string(uint64_t(random()) % 1000000ull * 1000000ull + uint64_t(random()) % 1000000ull);
            } else if (row == 2 && !seedText_.empty()) {
                result.command = MenuCommand::NewUniverse;
                result.seed = std::strtoull(seedText_.c_str(), nullptr, 10);
            }
            break;
        default: break;
    }
    return result;
}

MenuResult Menu::key(int key, const MenuSituation& at) {
    MenuResult result;
    const int count = int(rows(at).size());
    if (rebind_ >= 0) {
        // The next key pressed becomes the action's key; Esc leaves it as it was. The digits and
        // Backspace have their own work and cannot be taken.
        if (key != kEscape && !(key >= kDigit0 && key <= kDigit9) && key != kBackspace) {
            settings_.key[rebind_] = key;
            store(result);
        }
        rebind_ = -1;
        return result;
    }
    if (page_ == MenuPage::Multiplayer && item_ <= 1 && key == kBackspace) {
        std::string& field = item_ == 0 ? serverText_ : nameText_;
        if (!field.empty()) field.pop_back();
        return result;
    }
    if (page_ == MenuPage::NewGalaxy) {
        const int digit = key >= kDigit0 && key <= kDigit9 ? key - kDigit0 : (key >= kKeypad0 && key <= kKeypad9 ? key - kKeypad0 : -1);
        if (digit >= 0 && seedText_.size() < 19) {
            seedText_ += char('0' + digit);
            return result;
        }
        if (key == kBackspace && !seedText_.empty()) {
            seedText_.pop_back();
            return result;
        }
    }
    if (page_ == MenuPage::Guide && (key == kLeft || key == kRight)) {
        const int pages = int(guidePages(settings_).size());
        guidePage_ = std::clamp(guidePage_ + (key == kRight ? 1 : -1), 0, pages - 1);
        result.click = true;
        return result;
    }
    if (page_ == MenuPage::Bookmarks && (key == kDelete || key == kBackspace) && item_ < int(at.bookmarks.size())) {
        // The row chosen stays where it is: the next bookmark, or the row that adds this place.
        result.command = MenuCommand::RemoveBookmark;
        result.bookmark = size_t(item_);
        return result;
    }
    const int perColumn = twoColumns(count) ? (count + 1) / 2 : count;
    switch (key) {
        case kEscape:
            if (page_ == MenuPage::Main) result.command = MenuCommand::Close;
            else open(page_ == MenuPage::Guide ? MenuPage::Tutorial : MenuPage::Main, at);
            break;
        case kTab: item_ = (item_ + 1) % count; break;
        case kUp: item_ = (item_ + count - 1) % count; break;
        case kDown: item_ = (item_ + 1) % count; break;
        case kLeft:
        case kRight:
            if (page_ == MenuPage::Audio && item_ < 3) {
                const float level = item_ == 0 ? settings_.master : (item_ == 1 ? settings_.music : settings_.effects);
                setVolume(item_, double(level) + (key == kLeft ? -0.05 : 0.05), result);
            } else if (twoColumns(count)) {
                item_ = std::min(count - 1, (item_ + perColumn) % (2 * perColumn));
            }
            break;
        case kEnter:
        case kKeypadEnter:
        case kSpace:
            if (page_ == MenuPage::Multiplayer && item_ <= 1 && key == kSpace) break;   // typed, not a click
            return activate(item_ == 0 && page_ == MenuPage::NewGalaxy ? 2 : (page_ == MenuPage::Multiplayer && item_ <= 1 ? 2 : item_), at);
        default: break;
    }
    return result;
}

bool Menu::character(unsigned codepoint) {
    if (page_ != MenuPage::Multiplayer || item_ > 1) return false;
    // The address takes letters, digits, dots, colons and dashes; the name no spaces.
    std::string& field = item_ == 0 ? serverText_ : nameText_;
    const bool fits = item_ == 0 ? (std::isalnum(int(codepoint)) || codepoint == '.' || codepoint == ':' || codepoint == '-')
                                 : (codepoint > 32 && codepoint <= 126);
    if (codepoint < 128 && fits && field.size() < 40) field += char(codepoint);
    return true;
}

void Menu::hover(int row) {
    if (row >= 0 && rebind_ < 0) item_ = row;
}

MenuResult Menu::click(int row, double level, const MenuSituation& at) {
    const std::vector<MenuRow> rows = this->rows(at);
    if (row < 0 || row >= int(rows.size())) return {};
    item_ = row;
    if (rows[size_t(row)].kind == MenuRow::Kind::Slider) {
        MenuResult result;
        setVolume(row, level, result);
        return result;
    }
    return activate(row, at);
}

}  // namespace wx
