// The menu module on its own: its pages, the keys and clicks it takes, what it asks the game to do,
// and the settings it edits and stores.
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/paths.h"
#include "game/menu.h"
#include "game/training.h"
#include "test_dirs.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

// GLFW key codes.
constexpr int kEscape = 256, kEnter = 257, kBackspace = 259, kDelete = 261, kRight = 262, kLeft = 263, kDown = 264, kUp = 265;

MenuSituation inWorld() {
    MenuSituation at;
    at.inWorld = true;
    at.seed = 42;
    at.serverStatus = "offline";
    at.bookmarks = {{"Sol", "here"}, {"Vega", "25 ly"}};
    return at;
}

// Presses Down until the row with this label is chosen, then Enter.
MenuResult choose(Menu& menu, const MenuSituation& at, const std::string& label) {
    for (int i = 0; i < 64; ++i) {
        if (menu.rows(at)[size_t(menu.item())].label == label) return menu.key(kEnter, at);
        menu.key(kDown, at);
    }
    CHECK(!"row not found");
    return {};
}

void testTitle() {
    Settings settings;
    Menu menu(settings);
    MenuSituation title;
    title.seed = 7;
    CHECK(!menu.isOpen());
    menu.open(MenuPage::Main, title);
    CHECK(menu.isOpen() && menu.page() == MenuPage::Main && menu.item() == 0);
    CHECK(menu.rows(title).size() == 10 && menu.rows(title)[0].label == "Play" && menu.rows(title)[1].label == "Find Earth (Lost)");
    // Esc does not leave the title menu by itself: it asks the game, which keeps it open.
    CHECK(menu.key(kEscape, title).command == MenuCommand::Close);
    MenuResult r = menu.key(kEnter, title);
    CHECK(r.command == MenuCommand::Play && r.click);
    menu.key(kDown, title);
    CHECK(menu.key(kEnter, title).command == MenuCommand::PlayLostEarth);
    menu.key(kDown, title);
    menu.key(kDown, title);
    CHECK(menu.key(kEnter, title).command == MenuCommand::PlaySaved);
    menu.key(kUp, title);
    menu.key(kUp, title);
    menu.key(kUp, title);
    menu.key(kUp, title);
    CHECK(menu.rows(title)[size_t(menu.item())].label == "Quit");
    CHECK(menu.key(kEnter, title).command == MenuCommand::Quit);
    menu.close();
    CHECK(!menu.isOpen());
}

void testPausedPages() {
    Settings settings;
    Menu menu(settings);
    const MenuSituation at = inWorld();
    menu.open(MenuPage::Main, at);
    CHECK(menu.rows(at)[0].label == "Resume" && menu.rows(at)[2].value == "2");
    CHECK(choose(menu, at, "Resume").command == MenuCommand::Close);
    menu.open(MenuPage::Main, at);
    CHECK(choose(menu, at, "Save the position").command == MenuCommand::SavePosition);
    CHECK(choose(menu, at, "Load the position").command == MenuCommand::LoadPosition);
    // A page, and back: by its Back row, or by Esc.
    CHECK(choose(menu, at, "Audio").command == MenuCommand::None && menu.page() == MenuPage::Audio);
    CHECK(choose(menu, at, "Back").click && menu.page() == MenuPage::Main && menu.item() == 0);
    choose(menu, at, "Key bindings");
    CHECK(menu.page() == MenuPage::Keys && menu.twoColumns(int(menu.rows(at).size())));
    CHECK(menu.key(kEscape, at).command == MenuCommand::None && menu.page() == MenuPage::Main);
    // The ship's design: each press shows the next, and the game is told to draw it so.
    CHECK(settings.ship == ShipDesign::Modern);
    MenuResult ship = choose(menu, at, "Ship");
    CHECK(ship.command == MenuCommand::ShipChanged && ship.click && settings.ship == ShipDesign::Classic);
    CHECK(menu.page() == MenuPage::Main && menu.rows(at)[size_t(menu.item())].value == "Classic");
    CHECK(choose(menu, at, "Ship").command == MenuCommand::ShipChanged && settings.ship == ShipDesign::Runic);
    CHECK(menu.rows(at)[size_t(menu.item())].value == "Runic");
    CHECK(choose(menu, at, "Ship").command == MenuCommand::ShipChanged && settings.ship == ShipDesign::Modern);
}

void testKeys(const std::string& path) {
    Settings settings;
    Menu menu(settings);
    menu.keepSettingsIn(path);                   // the file does not exist yet: the defaults are kept
    const MenuSituation at = inWorld();
    menu.open(MenuPage::Keys, at);
    CHECK(int(menu.rows(at).size()) == kActionCount + 2);
    // Enter waits for a key; a digit is refused, the next key taken and stored.
    menu.key(kEnter, at);
    CHECK(menu.rebinding() == 0 && menu.rows(at)[0].value == "press a key...");
    menu.key('5', at);
    CHECK(menu.rebinding() == -1 && settings.key[int(Action::Forward)] == 'W');
    menu.key(kEnter, at);
    menu.hover(3);                               // the pointer does not move the row while a key is awaited
    CHECK(menu.item() == 0);
    menu.key('Z', at);
    CHECK(settings.key[int(Action::Forward)] == 'Z');
    Settings stored;
    std::string error;
    CHECK(readSettings(path, stored, error) && stored.key[int(Action::Forward)] == 'Z');
    // A key on two actions, and on them alone: each names the other.
    settings.key[int(Action::Forward)] = settings.key[int(Action::Back)] = 999;
    CHECK(menu.sharedWith(int(Action::Forward)) == "Back" && menu.sharedWith(int(Action::Back)) == "Forward");
    CHECK(menu.sharedWith(int(Action::Jump)).empty());
    // Right goes to the same row of the second column.
    const int count = int(menu.rows(at).size());
    menu.key(kRight, at);
    CHECK(menu.item() == (count + 1) / 2);
    // Restoring the defaults.
    CHECK(choose(menu, at, "Restore the default keys").click);
    CHECK(settings.key[int(Action::Forward)] == 'W' && settings.key[int(Action::Back)] == 'S');
    CHECK(readSettings(path, stored, error) && stored.key[int(Action::Forward)] == 'W');
}

void testAudio() {
    Settings settings;
    Menu menu(settings);
    const MenuSituation at = inWorld();
    menu.open(MenuPage::Audio, at);
    CHECK(menu.rows(at)[0].kind == MenuRow::Kind::Slider && menu.rows(at)[0].value == "100 %");
    CHECK(menu.key(kRight, at).click && settings.master == 1.0f);      // kept within 0..1
    menu.key(kLeft, at);
    CHECK(settings.master == 0.95f);
    // A click on a bar sets the level where it lands, to the nearest twentieth.
    const MenuResult r = menu.click(1, 0.33, at);
    CHECK(r.click && r.command == MenuCommand::None && menu.item() == 1 && settings.music == 0.35f);
    menu.click(2, -3.0, at);
    CHECK(settings.effects == 0.0f && menu.rows(at)[2].value == "  0 %");
}

void testNewGalaxy() {
    Settings settings;
    Menu menu(settings);
    const MenuSituation at = inWorld();
    menu.open(MenuPage::NewGalaxy, at);
    CHECK(menu.rows(at)[0].value.rfind("42", 0) == 0);
    menu.key('7', at);
    menu.key(kBackspace, at);
    menu.key(kBackspace, at);
    menu.key('9', at);
    menu.key(320 + 1, at);      // keypad 1
    const MenuResult r = menu.key(kEnter, at);
    CHECK(r.command == MenuCommand::NewUniverse && r.seed == 491);
    // A random seed is offered, then started.
    menu.open(MenuPage::NewGalaxy, at);
    menu.click(1, 0, at);
    const MenuResult random = menu.click(2, 0, at);
    CHECK(random.command == MenuCommand::NewUniverse);
}

void testMultiplayer() {
    Settings settings;
    settings.server = "old.example.com";
    Menu menu(settings);
    const MenuSituation at = inWorld();
    menu.open(MenuPage::Multiplayer, at);
    CHECK(menu.rows(at)[0].value.rfind("old.example.com", 0) == 0 && menu.rows(at)[2].label == "Connect");
    // The address takes no spaces; Space types, it does not connect.
    for (int i = 0; i < 15; ++i) menu.key(kBackspace, at);
    for (char c : std::string("example.com:7 ")) CHECK(menu.character(unsigned(c)));
    CHECK(menu.key(' ', at).command == MenuCommand::None);
    menu.key(kDown, at);
    for (int i = 0; i < 5; ++i) menu.key(kBackspace, at);     // "Pilot", from the settings
    for (char c : std::string("Ada")) menu.character(unsigned(c));
    CHECK(settings.server == "old.example.com");     // nothing changes before Connect
    const MenuResult r = menu.key(kEnter, at);
    CHECK(r.command == MenuCommand::Connect && settings.server == "example.com:7" && settings.playerName == "Ada");
    // Away from the fields, characters are not the menu's.
    menu.open(MenuPage::Main, at);
    CHECK(!menu.character('a'));
    menu.open(MenuPage::Multiplayer, at);
    menu.key(kDown, at);
    menu.key(kDown, at);
    menu.key(kDown, at);
    CHECK(menu.key(kEnter, at).command == MenuCommand::Disconnect);
}

void testBookmarks() {
    Settings settings;
    Menu menu(settings);
    const MenuSituation at = inWorld();
    menu.open(MenuPage::Bookmarks, at);
    CHECK(menu.rows(at).size() == 4 && menu.rows(at)[1].label == "Vega" && menu.rows(at)[1].value == "25 ly");
    menu.key(kDown, at);
    MenuResult r = menu.key(kEnter, at);
    CHECK(r.command == MenuCommand::GoToBookmark && r.bookmark == 1);
    r = menu.key(kDelete, at);
    CHECK(r.command == MenuCommand::RemoveBookmark && r.bookmark == 1);
    menu.key(kDown, at);
    CHECK(menu.key(kDelete, at).command == MenuCommand::None);      // the row that adds this place
    CHECK(menu.key(kEnter, at).command == MenuCommand::AddBookmark);
}

void testTutorial() {
    Settings settings;
    Menu menu(settings);
    MenuSituation at;
    menu.open(MenuPage::Tutorial, at);
    CHECK(int(menu.rows(at).size()) == kLessonCount + 2);       // the lessons, the guide, back
    menu.key(kDown, at);
    MenuResult r = menu.key(kEnter, at);
    CHECK(r.command == MenuCommand::StartLesson && r.lesson == 1);
    // While a lesson is played there is a way out of it.
    at.inWorld = true;
    at.lesson = 1;
    CHECK(int(menu.rows(at).size()) == kLessonCount + 3);
    CHECK(menu.click(kLessonCount, 0, at).command == MenuCommand::LeaveTutorial);
    menu.click(kLessonCount + 1, 0, at);
    CHECK(menu.page() == MenuPage::Guide);
    menu.key(kEscape, at);
    CHECK(menu.page() == MenuPage::Tutorial);
    menu.key(kEscape, at);
    CHECK(menu.page() == MenuPage::Main);
}

void testGuide() {
    Settings settings;
    Menu menu(settings);
    const MenuSituation title;
    const int pages = int(guidePages(settings).size());
    CHECK(pages >= 2);
    menu.setGuidePage(100);
    CHECK(menu.guidePage() == pages - 1);
    menu.setGuidePage(0);
    menu.open(MenuPage::Guide, title);
    CHECK(menu.key(kRight, title).click && menu.guidePage() == 1);
    menu.key(kLeft, title);
    menu.key(kLeft, title);
    CHECK(menu.guidePage() == 0);
    menu.key(kEnter, title);                         // Next page
    CHECK(menu.guidePage() == 1 && menu.rows(title)[0].value == "2 / " + std::to_string(pages));
    // The pages show the player's own keys.
    settings.key[int(Action::Jump)] = 'K';
    bool named = false;
    for (const GuidePage& page : guidePages(settings))
        for (const std::string& line : page.lines) named = named || line.find("K: jump through hyperspace") != std::string::npos;
    CHECK(named);
}

}  // namespace

int main() {
    const std::filesystem::path dir = testDirectory("wormhole-xtrem-test-menu");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    testTitle();
    testPausedPages();
    testKeys(utf8Path(dir / "settings.txt"));
    testAudio();
    testNewGalaxy();
    testMultiplayer();
    testBookmarks();
    testTutorial();
    testGuide();
    std::filesystem::remove_all(dir);
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("menu: all checks passed\n");
    return 0;
}
