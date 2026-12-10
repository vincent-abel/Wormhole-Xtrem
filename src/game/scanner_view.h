// How the scanner is shown: its panels and markers on the HUD, and its spheres in space. These only
// read the scanner (game/scanner.h).
#pragma once

#include <functional>
#include <vector>

#include "game/scanner.h"
#include "game/settings.h"
#include "render/scan_renderer.h"
#include "ui/hud_style.h"

namespace wx {

// Projects a point given from the camera, in km, onto the screen; false when it is behind.
using ScreenProjector = std::function<bool(const dvec3& fromCameraKm, float& x, float& y)>;

// The directional scanner's panel: what it sees round the ship, each signature with what is known
// of it, coloured by its lock. Returns the bottom of what it drew (y when nothing is drawn).
float drawDScanPanel(ui::Canvas& ui, const Scanner& scanner, const ScanSituation& at, const Settings& settings, float x, float y);
// Under it, the probes: the formation, the scan under way, and what it found.
float drawProbePanel(ui::Canvas& ui, const Scanner& scanner, const ScanSituation& at, const Settings& settings, float x, float y);
// The name and lock of what the probes found, over where they placed it.
void drawScanMarkers(ui::Canvas& ui, const Scanner& scanner, const ScanSituation& at, const ScreenProjector& project, float width, float height);
// The probes and their reach, the spheres round what they found, and the directional scanner's
// reach between the stars.
void addScanSpheres(const Scanner& scanner, const ScanSituation& at, const dvec3& cameraOffsetKm, std::vector<ScanSphere>& out);

}  // namespace wx
