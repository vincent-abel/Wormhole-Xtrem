// How the session is shown on the HUD: the chat and the galactic directory. These only read the
// session (game/net_session.h).
#pragma once

#include <string>

#include "game/net_session.h"
#include "ui/hud_style.h"

namespace wx {

// The last lines of the chat at the bottom left, and the line being typed; `lift` raises it (on
// foot, above the bar of prompts). Nothing when there is nothing to show.
void drawChat(ui::Canvas& ui, const NetSession& net, double time, float height, float lift);
// The directory's panel on the right, under the bookmarks tab: the public beacons, or offline the
// world the ship is near (`currentWorld`, its display address; empty when there is none).
void drawDirectory(ui::Canvas& ui, const NetSession& net, const std::string& closeKey, const GalaxyCell& galaxy,
                   const std::string& currentWorld, float width);

}  // namespace wx
