#include "game/ship_rest.h"

#include <algorithm>
#include <cmath>

namespace wx {

namespace {
struct Spot {
    double right, aft;
};
// Where the legs stand, and the outline of the hull from the nose to the tail and the wing tips.
constexpr Spot kLegs[] = {{0, -12}, {-5, 9}, {5, 9}};
constexpr Spot kOutline[] = {{0, -23}, {-5, -10}, {5, -10}, {-10, 6}, {10, 6}, {-8, 17}, {8, 17}, {0, 21}};
constexpr double kHalfOnBankM = 100.0;
}  // namespace

ShipRest shipRest(const GroundUnder& ground) {
    ShipRest rest;
    const GroundAt centre = ground(0, 0);
    if (centre.depthM <= 0) return rest;
    rest.depthM = centre.depthM;
    // The legs reach the highest of the bed under them, but never stand higher than on a shore.
    double bedM = -centre.depthM;
    for (const Spot& s : kLegs) {
        const GroundAt g = ground(s.right, s.aft);
        bedM = std::max(bedM, g.surfaceM - g.depthM - centre.surfaceM);
    }
    rest.centreM = std::clamp(bedM + kShipStandM, -kShipDraughtM, kShipStandM);
    rest.afloat = rest.centreM <= -kShipDraughtM;
    if (bedM > -0.3) return rest;                // it stands at the water's edge, as on land
    for (const Spot& s : kOutline) {
        const GroundAt g = ground(s.right, s.aft);
        const double over = std::clamp((g.surfaceM - g.depthM - centre.surfaceM + 0.9) / 1.2, 0.0, 1.0);
        rest.offRight -= over * s.right / 10.0;
        rest.offAft -= over * s.aft / 23.0;
    }
    const double most = std::max(1.0, std::hypot(rest.offRight, rest.offAft));
    rest.offRight /= most;
    rest.offAft /= most;
    return rest;
}

double berthUnevenM(const GroundUnder& ground) {
    const GroundAt centre = ground(0, 0);
    double low = centre.surfaceM, high = low, shallowest = centre.depthM, deepest = shallowest;
    auto look = [&](const Spot& s) {
        const GroundAt g = ground(s.right, s.aft);
        low = std::min(low, g.surfaceM), high = std::max(high, g.surfaceM);
        shallowest = std::min(shallowest, g.depthM), deepest = std::max(deepest, g.depthM);
    };
    for (const Spot& s : kLegs) look(s);
    for (const Spot& s : kOutline) look(s);
    if (deepest <= 0) return high - low;
    return shallowest > kShipStandM + kShipDraughtM ? 0.0 : kHalfOnBankM + high - low;
}

}  // namespace wx
