// How the ship rests on the ground or on the water under it: on its legs on land and on the bed of
// shallow water, each foot on the ground and the hull leaning with a gentle slope, on its hull where
// the water is deep enough to carry it. It knows nothing of the game: it asks for the ground at places
// round the ship, given in metres in the ship's frame.
#pragma once
#include <functional>

#include "render/ship_design.h"

namespace wx {

inline constexpr double kShipStandM = 1.8;       // from the ship's centre down to the ground its legs stand on
inline constexpr double kShipDraughtM = 0.6;     // how deep its centre lies under the water that carries it
inline constexpr double kBerthSlackM = 0.7;      // ground that rises and falls by less than this under the hull is level
inline constexpr double kRestSlopeMost = 0.175;  // radians (10 degrees): on a steeper slope the ship stands level, as on a bad berth
inline constexpr double kLegReachM = 1.0;        // how much longer than at rest a leg can stretch to find the ground
inline constexpr double kLegGiveM = 0.2;         // and how much shorter it can sink into itself under a bump
inline constexpr int kMostFeet = 4;

// The ground at a place: the height of what one sees of it (the water where there is any), and the
// depth of that water; metres, the heights all from one same level.
struct GroundAt {
    double surfaceM = 0, depthM = 0;
};
// `rightM` to the right of the ship's centre, `aftM` towards its tail.
using GroundUnder = std::function<GroundAt(double rightM, double aftM)>;

struct ShipRest {
    double centreM = kShipStandM;     // the ship's centre at rest, above the surface under it
    double depthM = 0;                // of the water under it; 0 on land
    bool afloat = false;              // the water carries it
    // The way to open water when a bank is against the hull (to the right, towards the tail; 0..1).
    double offRight = 0, offAft = 0;
    // How it leans to lie along the slope its feet stand on (radians): the nose up about the ship's
    // right, then the right side down about its heading (Quat::axisAngle(fwd, roll) *
    // Quat::axisAngle(right, pitch), the axes those of the level ship). Both 0 afloat.
    double pitch = 0, roll = 0;
    // The ground is too steep or too rough under it to lie along: it stands level on its centre.
    bool steep = false;
    // How much longer than at rest each leg is (metres, along the ship's up; negative: shorter), in the
    // order of shipFeet(design), so that each foot stands on the ground under it as far as the legs
    // reach (kLegReachM, kLegGiveM). 0 afloat.
    double legM[kMostFeet] = {};
};
ShipRest shipRest(const GroundUnder& ground, ShipDesign design = ShipDesign::Modern);

// How good a place is for the ship to come down at: by how many metres the ground under the hull rises
// and falls off the slope it would lie along (off the level where that slope is too steep), or 0 where
// open water carries it; more than any land where it would lie half on a bank.
double berthUnevenM(const GroundUnder& ground);

}  // namespace wx
