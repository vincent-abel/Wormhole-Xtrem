// How the naming of a world is shown on the HUD (game/world_naming.h, which this only reads).
#pragma once

#include <string>

#include "game/world_naming.h"
#include "ui/hud_style.h"

namespace wx {

// The proposal, one line that asks for nothing, or the field being typed in; centred on cx, its top
// at y. `address`: the world's display address; `key`: the one that opens the field.
void drawWorldNaming(ui::Canvas& ui, const WorldNaming& naming, const std::string& address, const std::string& key, double time, float cx, float y);

}  // namespace wx
