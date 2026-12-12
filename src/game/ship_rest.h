// How the ship rests on the ground or on the water under it: on its legs on land and on the bed of
// shallow water, on its hull where the water is deep enough to carry it. It knows nothing of the game:
// it asks for the ground at places round the ship, given in metres in the ship's frame.
#pragma once
#include <functional>

namespace wx {

inline constexpr double kShipStandM = 1.8;       // from the ship's centre down to the ground its legs stand on
inline constexpr double kShipDraughtM = 0.6;     // how deep its centre lies under the water that carries it
inline constexpr double kBerthSlackM = 0.7;      // ground that rises and falls by less than this under the hull is level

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
};
ShipRest shipRest(const GroundUnder& ground);

// How good a place is for the ship to come down at: by how many metres the ground rises and falls under
// the hull, or 0 where open water carries it; more than any land where it would lie half on a bank.
double berthUnevenM(const GroundUnder& ground);

}  // namespace wx
