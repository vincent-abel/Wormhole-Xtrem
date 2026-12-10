// How the bookmarks are shown on the HUD: a tab in the top right corner, and the list it opens under
// it. This only reads the bookmarks (game/bookmarks.h); what it drew goes back to them as a layout.
#pragma once

#include "game/bookmarks.h"
#include "game/settings.h"
#include "ui/hud_style.h"

namespace wx {

// The cursor, for what it hovers: only when it is free (not steering the ship or the look).
struct HudPointer {
    bool free = false;
    double x = 0, y = 0;
};

// Draws the tab, or the list when it is open. screenWidth: of the picture; topRight and topBottom: the
// right edge and the bottom of the place's name at the top, not to be covered; bottomLimit: where the
// list must stop (the range gauge in flight). Returns where its buttons are, for Bookmarks::placed.
BookmarkHudLayout drawBookmarkHud(ui::Canvas& ui, const Bookmarks& bookmarks, const BookmarkSituation& at, const Settings& settings,
                                  const HudPointer& pointer, float screenWidth, float topRight, float topBottom, float bottomLimit);

}  // namespace wx
