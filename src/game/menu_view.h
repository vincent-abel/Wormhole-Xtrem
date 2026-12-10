// How the menu is shown: its panel, its rows and the page of the tutorial, over the world or, on the
// title menu, over a slowly turning ring. These only read the menu (game/menu.h). Sizes follow the
// scale of the interface; positions are in framebuffer pixels.
#pragma once

#include "game/menu.h"
#include "ui/hud_style.h"

namespace wx {

struct MenuBox {
    float x, y, w, h;
};

// The room the tutorial's text takes above its rows.
float tutorialBodyHeight(const ui::Canvas& ui, const Settings& settings);
// Where a row of the open page is drawn: one column, or two for the long lists.
MenuBox menuBox(const ui::Canvas& ui, const Menu& menu, const MenuSituation& at, int row, int count, int fbW, int fbH);
// The row under a point, or -1.
int menuRowAt(const ui::Canvas& ui, const Menu& menu, const MenuSituation& at, double x, double y, int fbW, int fbH);
// Draws the open menu, and flushes what was drawn. uiClock: the clock of the interface, in seconds.
void drawMenu(ui::Canvas& ui, const Menu& menu, const MenuSituation& at, int fbW, int fbH, double uiClock);

}  // namespace wx
