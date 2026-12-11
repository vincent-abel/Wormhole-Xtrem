// How the tutorial is shown on the HUD (game/training.h, which this only reads).
#pragma once

#include "game/training.h"
#include "ui/hud_style.h"

namespace wx {

// The lesson, its steps as marks, and what to do now, in a panel whose bottom right corner is given.
void drawTraining(ui::Canvas& ui, const Training& training, const Settings& settings, float right, float bottom);

}  // namespace wx
