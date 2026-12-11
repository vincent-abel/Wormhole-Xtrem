// How the session is shown on the HUD: the chat and the galactic directory. These only read the
// session (game/net_session.h).
#pragma once

#include <string>
#include <vector>

#include "game/net_session.h"
#include "ui/hud_style.h"

namespace wx {

// The last lines of the chat at the bottom left, and the line being typed; `lift` raises it (on
// foot, above the bar of prompts). Nothing when there is nothing to show.
void drawChat(ui::Canvas& ui, const NetSession& net, double time, float height, float lift);

// What the directory shows, ready to draw (see Game::directoryView).
struct DirectoryView {
    struct World {
        std::string name;            // its display address
        std::string about;           // what it is; may be empty, as the next three
        std::string discoveredBy, relitBy;
        std::string traffic;         // who is there and who came
    };
    bool online = false;
    bool discoverers = false;        // the second tab
    std::string key;                 // turns to the next tab, then closes
    std::string self;                // the player's name, lit in the table
    std::vector<World> worlds;
    std::vector<DiscovererRecord> rows;
};
// The directory's panel on the right, under the bookmarks tab, with its two tabs.
void drawDirectory(ui::Canvas& ui, const DirectoryView& view, float width, float height);

}  // namespace wx
