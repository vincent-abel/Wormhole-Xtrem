#include "game/ship_rest.h"

#include <algorithm>
#include <cmath>

namespace wx {

namespace {
struct Spot {
    double right, aft;
};
// The outline of the hull from the nose to the tail and the wing tips, and its middle.
constexpr Spot kOutline[] = {{0, -23}, {-5, -10}, {5, -10}, {-10, 6}, {10, 6}, {-8, 17}, {8, 17}, {0, 21}, {0, 0}};
constexpr double kHalfOnBankM = 100.0;
constexpr double kHullClearM = 0.9;      // what the hull leaves over the plane its feet stand on

// The plane h = h0 + a * right + b * aft nearest to some heights (least squares).
struct Plane {
    double h0 = 0, a = 0, b = 0;
    double at(double right, double aft) const { return h0 + a * right + b * aft; }
    double slope() const { return std::atan(std::hypot(a, b)); }
};
Plane fitPlane(const Spot* spots, const double* h, int n) {
    double sx = 0, sz = 0, sxx = 0, sxz = 0, szz = 0, sh = 0, sxh = 0, szh = 0;
    for (int i = 0; i < n; ++i) {
        const double x = spots[i].right, z = spots[i].aft;
        sx += x, sz += z, sxx += x * x, sxz += x * z, szz += z * z, sh += h[i], sxh += x * h[i], szh += z * h[i];
    }
    // | n  sx  sz  | |h0|   | sh  |
    // | sx sxx sxz | |a | = | sxh |
    // | sz sxz szz | |b |   | szh |
    const double m[3][3] = {{double(n), sx, sz}, {sx, sxx, sxz}, {sz, sxz, szz}}, r[3] = {sh, sxh, szh};
    auto det = [](const double (&q)[3][3]) {
        return q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) - q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0]) + q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0]);
    };
    const double d = det(m);
    Plane p;
    if (std::fabs(d) < 1e-9) {
        p.h0 = n > 0 ? sh / n : 0.0;
        return p;
    }
    double c[3];
    for (int k = 0; k < 3; ++k) {
        double q[3][3];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) q[i][j] = j == k ? r[i] : m[i][j];
        c[k] = det(q) / d;
    }
    p.h0 = c[0], p.a = c[1], p.b = c[2];
    return p;
}

// The slope under the feet of the design: the plane they stand on, raised so that none is deeper under
// the ground than its leg can sink into itself, and whether the hull can lie along it (not too steep,
// and nothing under the hull higher). With the ground under each foot.
struct Footing {
    Plane plane;
    bool fits = false;
    int feet = 0;
    double ground[kMostFeet] = {};
};
Footing footing(const GroundUnder& ground, ShipDesign design, double fromM) {
    const ShipFeet feet = shipFeet(design);
    // The slope is that of the ground under the feet and round the hull, so that a stone or a hollow
    // under one foot is taken up by its leg rather than tilting the whole ship.
    constexpr int kOutlineSpots = int(std::size(kOutline));
    Spot spots[kMostFeet + kOutlineSpots];
    double h[kMostFeet + kOutlineSpots];
    Footing f;
    const int n = f.feet = std::min(feet.count, kMostFeet);
    for (int i = 0; i < n + kOutlineSpots; ++i) {
        spots[i] = i < n ? Spot{feet.foot[i].x, feet.foot[i].z} : kOutline[i - n];
        const GroundAt g = ground(spots[i].right, spots[i].aft);
        h[i] = g.surfaceM - g.depthM - fromM;
        if (i < n) f.ground[i] = h[i];
    }
    // Raised so that no foot is deeper than its leg can sink; how far the worst foot then hangs
    // over the ground beyond the reach of its leg.
    auto settle = [&](Plane& p) {
        double sunk = 0, hang = 0;
        for (int i = 0; i < n; ++i) sunk = std::max(sunk, h[i] - p.at(spots[i].right, spots[i].aft) - kLegGiveM);
        p.h0 += sunk;
        for (int i = 0; i < n; ++i) hang = std::max(hang, p.at(spots[i].right, spots[i].aft) - h[i] - kLegReachM);
        return hang;
    };
    f.plane = fitPlane(spots, h, n + kOutlineSpots);
    // Where the ground round the hull stands well above that under the feet (on a ridge), the slope
    // of the feet alone, if it leaves them nearer the ground.
    if (const double hang = settle(f.plane); hang > 0.02) {
        Plane feetOnly = fitPlane(spots, h, n);
        if (settle(feetOnly) < hang) f.plane = feetOnly;
    }
    f.fits = f.plane.slope() <= kRestSlopeMost;
    for (int i = n; i < n + kOutlineSpots && f.fits; ++i) f.fits = h[i] < f.plane.at(spots[i].right, spots[i].aft) + kHullClearM;
    return f;
}
// The height of the centre of a ship whose feet stand on the plane, over its point under the centre.
double standOver(const Plane& p) { return kShipStandM * std::sqrt(1.0 + p.a * p.a + p.b * p.b); }
void leanAlong(ShipRest& rest, const Plane& p, double amount) {
    rest.roll = std::atan(-p.a) * amount;
    rest.pitch = std::atan(-p.b * std::cos(std::atan(-p.a))) * amount;
}
// Each leg stretched or sunk into itself to put its foot on the ground, as far as it goes: the soles
// of a ship whose centre is at rest.centreM lie on the plane of slope `lean` through the point
// kShipStandM under it (measured square to the ground, as the legs stand).
void reachDown(ShipRest& rest, const Footing& f, const Plane& lean, ShipDesign design) {
    const ShipFeet feet = shipFeet(design);
    const double tilt = std::sqrt(1.0 + lean.a * lean.a + lean.b * lean.b);
    const double sole = rest.centreM - kShipStandM * tilt;
    for (int i = 0; i < f.feet; ++i) {
        const double plane = sole + lean.a * feet.foot[i].x + lean.b * feet.foot[i].z;
        rest.legM[i] = std::clamp((plane - f.ground[i]) / tilt, -kLegGiveM, kLegReachM);
    }
}
}  // namespace

ShipRest shipRest(const GroundUnder& ground, ShipDesign design) {
    ShipRest rest;
    const GroundAt centre = ground(0, 0);
    const Footing foot = footing(ground, design, centre.surfaceM);
    if (centre.depthM <= 0) {
        // On land: on the slope if it is gentle, level on its centre otherwise.
        rest.steep = !foot.fits;
        if (foot.fits) {
            rest.centreM = foot.plane.h0 + standOver(foot.plane);
            leanAlong(rest, foot.plane, 1.0);
        }
        reachDown(rest, foot, foot.fits ? foot.plane : Plane{}, design);
        return rest;
    }
    rest.depthM = centre.depthM;
    // The legs reach the highest of the bed under them, but never stand higher than on a shore.
    const ShipFeet feet = shipFeet(design);
    double bedM = -centre.depthM;
    for (int i = 0; i < feet.count; ++i) {
        const GroundAt g = ground(feet.foot[i].x, feet.foot[i].z);
        bedM = std::max(bedM, g.surfaceM - g.depthM - centre.surfaceM);
    }
    const double standing = foot.fits ? foot.plane.h0 + standOver(foot.plane) : bedM + kShipStandM;
    rest.centreM = std::clamp(standing, -kShipDraughtM, kShipStandM);
    rest.afloat = rest.centreM <= -kShipDraughtM;
    rest.steep = !foot.fits;
    // Standing in the shallows it leans with the bed, less and less as the water comes to carry it.
    if (foot.fits && !rest.afloat) leanAlong(rest, foot.plane, std::clamp((rest.centreM + kShipDraughtM) / 1.0, 0.0, 1.0));
    if (!rest.afloat) {
        Plane lean;
        lean.a = -std::tan(rest.roll), lean.b = -std::tan(rest.pitch);
        reachDown(rest, foot, lean, design);
    }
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
    GroundAt seen[std::size(kOutline)];
    for (size_t i = 0; i < std::size(kOutline); ++i) {
        const GroundAt g = seen[i] = ground(kOutline[i].right, kOutline[i].aft);
        low = std::min(low, g.surfaceM), high = std::max(high, g.surfaceM);
        shallowest = std::min(shallowest, g.depthM), deepest = std::max(deepest, g.depthM);
    }
    if (deepest > 0) return shallowest > kShipStandM + kShipDraughtM ? 0.0 : kHalfOnBankM + high - low;
    // On land: how far the ground strays from the slope it lies along, if it may lie along it.
    double h[std::size(kOutline)];
    for (size_t i = 0; i < std::size(kOutline); ++i) h[i] = seen[i].surfaceM;
    const Plane p = fitPlane(kOutline, h, int(std::size(kOutline)));
    if (p.slope() > kRestSlopeMost) return high - low;
    double under = 0, over = 0;
    for (size_t i = 0; i < std::size(kOutline); ++i) {
        const double off = h[i] - p.at(kOutline[i].right, kOutline[i].aft);
        under = std::min(under, off), over = std::max(over, off);
    }
    return std::min(over - under, high - low);
}

}  // namespace wx
