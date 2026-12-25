// The menu opened with Esc, and the title menu shown before the game starts: its pages, the
// guide, and the settings it edits and keeps in their file.
//
// The menu keeps its own state: the page open, the row chosen, the fields being typed. What it needs
// of the game comes with each call (MenuSituation); what the game must do for it comes back as a
// MenuResult. It edits the player's settings in place and stores them itself.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "game/settings.h"

namespace wx {

enum class MenuPage { Closed, Main, Audio, Keys, NewGalaxy, Multiplayer, Tutorial, Bookmarks, Guide };

// A row of a page: a button, a volume slider, a key binding or a field to type in.
struct MenuRow {
    enum class Kind { Button, Slider, Key, Text };
    std::string label, value;
    Kind kind;
    double fraction;      // of a slider
};

// What the menu needs to know of the game.
struct MenuSituation {
    bool inWorld = false;              // false on the title menu, before anything is loaded
    bool online = false;               // connected to a server
    std::string serverStatus;          // what the Multiplayer rows show of the connection
    uint64_t seed = 0;                 // of the universe being played, offered by the New galaxy page
    struct Bookmark {
        std::string name, where;
    };
    // Those of the universe being played, in the order shown. Working out where one is can take a
    // while: `where` is only needed, and filled, while the Bookmarks page is open.
    std::vector<Bookmark> bookmarks;
    int lesson = -1;                   // of the tutorial, being played (a Lesson); -1: none
    double time = 0;                   // seconds, for the blinking cursor of the fields
};

// What the game is asked to do. The menu has already done its own part (the settings changed and
// stored, the page left as it was).
enum class MenuCommand {
    None,
    Close,             // close the menu (Resume, or Esc on the main page)
    Play,              // from the title menu: start the world and close the menu
    PlayLostEarth,     // from the title menu: start the Find Earth quest on the outer arm
    PlaySaved,         // from the title menu: start the world, close the menu and load the saved position
    Quit,
    SavePosition,      // close the menu and save the position
    LoadPosition,      // close the menu and load the saved position
    GoToBookmark,      // target the shown bookmark `bookmark`
    AddBookmark,       // bookmark this place
    RemoveBookmark,    // remove the shown bookmark `bookmark`
    Connect,           // start the world, close the menu and join the server now in the settings
    Disconnect,
    StartLesson,       // start the world, close the menu and play `lesson` of the tutorial
    LeaveTutorial,     // close the menu and go back to the game left for the tutorial
    NewUniverse,       // start the world, close the menu and start again in the universe of `seed`
    ShipChanged,       // the ship's design was changed in the settings: show it so at once
};

struct MenuResult {
    MenuCommand command = MenuCommand::None;
    size_t bookmark = 0;      // GoToBookmark, RemoveBookmark: its place among the bookmarks shown
    uint64_t seed = 0;        // NewUniverse
    int lesson = 0;           // StartLesson
    bool click = false;       // play the click, before anything else
    std::string notice;       // to show the player (the settings could not be stored), before the command
};

// The guide: what the tutorial (game/training.h) has you do, and the rest, to read. One page per
// thing to know, in the order a new player meets them. The keys are the player's own, so a key
// changed in the menu is shown changed here.
struct GuidePage {
    std::string heading;
    std::vector<std::string> lines;
};
std::vector<GuidePage> guidePages(const Settings& settings);

class Menu {
public:
    // The menu edits these settings in place: the game reads them, the menu writes them.
    explicit Menu(Settings& settings) : settings_(settings) {}

    // Where the settings are kept, read from it now; empty: nowhere (scripted runs keep the defaults).
    // Returns false when a file was named and could not be read.
    bool keepSettingsIn(const std::string& path);

    // Opens a page (from another page, or with the menu closed): the first row is chosen, and the
    // fields of the page are filled from the settings and the seed being played.
    void open(MenuPage page, const MenuSituation& at);
    void close();
    // The page of the guide shown when it opens, from 0; kept within the pages.
    void setGuidePage(int page);

    // The rows of the open page.
    std::vector<MenuRow> rows(const MenuSituation& at) const;
    // A key pressed while the menu is open (a GLFW key code).
    MenuResult key(int key, const MenuSituation& at);
    // A character typed: taken by the field being typed in, if any.
    bool character(unsigned codepoint);
    // The pointer is over this row (-1: none).
    void hover(int row);
    // A click on a row; on a slider, `level` is where it landed along the bar, 0..1 (not clamped).
    MenuResult click(int row, double level, const MenuSituation& at);

    bool isOpen() const { return page_ != MenuPage::Closed; }
    MenuPage page() const { return page_; }
    int item() const { return item_; }               // the row the keyboard is on
    int rebinding() const { return rebind_; }        // the action whose new key is awaited; -1: none
    int guidePage() const { return guidePage_; }
    const Settings& settings() const { return settings_; }
    // The long lists (the keys, many bookmarks) are drawn in two columns.
    bool twoColumns(int count) const { return page_ == MenuPage::Keys || (page_ == MenuPage::Bookmarks && count > 10); }
    // The other actions on the same key as `action`, by their labels ("" when it has its key alone).
    std::string sharedWith(int action) const;

private:
    MenuResult activate(int row, const MenuSituation& at);
    void setVolume(int row, double value, MenuResult& result);
    void store(MenuResult& result);

    Settings& settings_;
    std::string settingsPath_;          // where they are kept; empty: nowhere
    MenuPage page_ = MenuPage::Closed;
    int item_ = 0;
    int guidePage_ = 0;                 // the page of the guide last read
    int rebind_ = -1;
    std::string seedText_;              // the seed being typed for a new galaxy
    std::string serverText_, nameText_; // the Multiplayer page's fields while they are typed
};

}  // namespace wx
