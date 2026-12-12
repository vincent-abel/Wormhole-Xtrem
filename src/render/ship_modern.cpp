// The modern design of the player's ship (render/ship_design.h): one smooth hull, a rounded fuselage
// with a full nose that rises into a raised canopy, and two engine nacelles that grow out of its
// flanks and run aft, all blended into each other with wide fillets; swept wings with turned-down
// winglets, stabilisers on the nacelles, dark deep nozzles with petals, a smaller engine in the tail
// between them, landing gear and boarding stairs on the right side; and its livery, glossy white
// over a graphite underside, with orange lines and seams laid where its panels meet.
#include <algorithm>
#include <cstdio>

#include "render/ship_mesh.h"

namespace wx::shipmesh {

namespace {

constexpr const ShipMeasures& kShip = kModernShip;
// The zone of this design's livery after the shared ones (render/ship_mesh.h): the wings.
constexpr float kWingZone = 4.0f;

// ---- The shape of the hull ----
//
// The hull is one smooth body, given as a field: at every point, about how far the skin is
// (negative inside). It is the union of three shapes, blended where they meet by fillets: the
// fuselage, whose section is round above (a deck that falls in a full curve to the chine, where the
// hull is widest) and flatter below (down to the belly); the two engine nacelles, round, which grow
// out of the fuselage's flanks behind the cockpit and run aft to the nozzles; and the canopy's
// base, a flat-topped rise in the deck on which the glass stands, with the fairing that runs aft
// from the glass down into the deck. The skin is found along rays out of the fuselage's axis,
// station by station, and its normals from the field itself, so that it shades without facets.

constexpr double kBowZ = -23.4, kSternZ = 17.2;
// The fuselage: {z, height of the chine, half width at the chine, height of the deck above it,
// depth of the belly below it}. Within kNoseRound of the bow the section shrinks round to the tip.
constexpr double kBody[][5] = {{-23.40, 0.98, 0.72, 0.36, 0.26}, {-22.60, 0.98, 1.02, 0.52, 0.36}, {-21.50, 1.00, 1.36, 0.70, 0.45},
                               {-20.00, 1.02, 1.74, 0.92, 0.54}, {-18.00, 1.05, 2.08, 1.18, 0.62}, {-15.00, 1.12, 2.42, 1.52, 0.70},
                               {-11.00, 1.22, 2.72, 1.86, 0.78}, {-6.00, 1.29, 2.92, 2.08, 0.82},  {0.00, 1.33, 2.98, 2.18, 0.84},
                               {6.00, 1.35, 2.85, 2.18, 0.86},   {11.00, 1.36, 2.45, 2.02, 0.86},  {14.50, 1.38, 2.00, 1.80, 0.80},
                               {17.20, 1.40, 1.62, 1.52, 0.72}};
constexpr double kNoseRound = 1.5;
// How round the fuselage's section is: the exponents of the curves of the deck and of the belly
// (2 would be an ellipse; more is fuller in the shoulders, flatter on the belly).
constexpr double kDeckRound = 2.3, kBellyRound = 3.0;
struct Section {
    double chine, half, above, below;
};
Section bodyAt(double z) {
    static const std::array<Curve, 4> curves = [] {
        std::array<std::vector<Point>, 4> columns;
        for (const auto& row : kBody)
            for (size_t c = 0; c < 4; ++c) columns[c].push_back({row[0], row[c + 1]});
        return std::array<Curve, 4>{Curve(columns[0]), Curve(columns[1]), Curve(columns[2]), Curve(columns[3])};
    }();
    const double t = std::min(1.0, std::max(0.0, (z - kBowZ) / kNoseRound)), round = std::sqrt(t * (2.0 - t));
    return {curves[0](z), curves[1](z) * round, curves[2](z) * round, curves[3](z) * round};
}

// The engines' nacelles, either side of the fuselage, round the main engines (kModernShip in
// render/ship_design.h): from inside the fuselage behind the cockpit their section grows and moves
// out to its full radius ahead of the wings, then runs on to the stern. Aft of the fuselage each
// ends in a collar of bare metal round its nozzle (buildShip).
constexpr double kNacelleX = kShip.engines[1].x, kNacelleY = kShip.engines[1].y, kNacelleR = 1.45;
constexpr double kNacelleZ1 = 18.55, kNacelleTop = kNacelleY + kNacelleR, kNacelleBottom = kNacelleY - kNacelleR;
constexpr double kShroudR = 1.17;      // the round opening in the nacelle's end, where the nozzle is
double nacelleR(double z) {
    static const Curve curve({{-9.0, 0.0}, {-6.5, 0.55}, {-4.0, 1.00}, {-1.5, 1.30}, {1.0, 1.43}, {3.0, kNacelleR}, {kSternZ, kNacelleR}});
    return curve(z);
}
double nacelleX(double z) {
    static const Curve curve({{-9.0, 1.70}, {-4.0, 2.25}, {0.0, 2.55}, {2.0, kNacelleX}, {kSternZ, kNacelleX}});
    return curve(z);
}

// The canopy over the pilot (kCockpitEye in render/ship_design.h): a bubble of glass round the
// cockpit's room (render/cockpit_renderer.cpp), standing on a flat-topped rise of the hull; aft of
// it a fairing runs down into the deck. Its windscreen lies back along the room's, a little outside
// it. Its sections, in metres from the eyes (z aft): {z, half width at the sill, height of the top,
// half width of the top, rounding}; the foot of the glass is just under the room's sill
// (canopy::sillAt), low at the windscreen.
constexpr double kCanopy[][5] = {{-2.85, 1.00, -0.86, 0.94, 0.0},  {-2.55, 1.07, -0.58, 0.84, 0.18}, {-2.10, 1.17, -0.12, 0.74, 0.30},
                                 {-1.60, 1.26, 0.40, 0.68, 0.36},  {-1.10, 1.33, 0.74, 0.68, 0.40},  {-0.40, 1.36, 0.80, 0.72, 0.42},
                                 {0.62, 1.36, 0.78, 0.72, 0.42}};
double glassFoot(double z) { return canopy::sillAt(z) - 0.02; }      // from the eyes, z from the eyes
double glassHalf(double z) {                                          // the glass's half width at its foot, z from the eyes
    static const Curve curve([] {
        std::vector<Point> p;
        for (const auto& c : kCanopy) p.push_back({c[0], c[1]});
        return p;
    }());
    return curve(z);
}
constexpr double kGlassZ0 = kCockpitEyeZ + kCanopy[0][0], kGlassZ1 = kCockpitEyeZ + kCanopy[std::size(kCanopy) - 1][0];
// The rise under the canopy starts out of the deck at kCanopyZ0 and has gone back into it by kBaseZ1;
// the fairing starts just inside the glass's open end and has gone into the deck by kFairingZ1.
constexpr double kCanopyZ0 = kCockpitEyeZ - 3.9, kBaseZ1 = kGlassZ1 + 3.2, kFairingZ0 = kGlassZ1 - 0.02, kFairingZ1 = -6.4;
// The height of the sill of the glass at z, and the line from the eyes over the windscreen's foot,
// under which the rise ahead of the glass stays so that the pilot sees the nose over it.
double sillAt(double z) { return kCockpitEyeY + glassFoot(z - kCockpitEyeZ) + 0.02; }
double sightAt(double z) {
    return kCockpitEyeY + (sillAt(kGlassZ0) - kCockpitEyeY) * (kCockpitEyeZ - z) / (kCockpitEyeZ - kGlassZ0) - 0.03;
}

// About how far (x, y) is from the skin of a superellipse of half width w and half heights up and
// down, with the exponents of its curve above and below: negative inside.
double superellipse(double x, double y, double w, double up, double down, double nUp, double nDown) {
    const double h = y > 0 ? up : down, n = y > 0 ? nUp : nDown;
    if (w < 1e-4 || h < 1e-4) return std::hypot(x, y) + 0.5;
    const double u = std::fabs(x) / w + 1e-12, v = std::fabs(y) / h + 1e-12;
    const double su = std::pow(u, n), sv = std::pow(v, n), r = std::pow(su + sv, 1.0 / n);
    const double k = std::pow(r, 1.0 - n), gx = k * su / u / w, gy = k * sv / v / h;
    return (r - 1.0) / std::max(std::hypot(gx, gy), 1e-6);
}
// The union of two fields with a fillet `k` metres wide where they meet.
double blend(double a, double b, double k) {
    const double h = std::max(k - std::fabs(a - b), 0.0) / k;
    return std::min(a, b) - h * h * k * 0.25;
}
// A rectangle standing from far below up to `top`, of half width `half`, its top corners rounded.
double plinth(double x, double y, double half, double top, double round) {
    const double qx = std::fabs(x) - (half - round), qy = y - (top - round);
    return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - round;
}

// The parts of the field at a point: the fuselage's, a nacelle's, and the whole hull's.
struct Field {
    double body, nacelle, hull;
};
Field fieldAt(double x, double y, double z) {
    if (z < kBowZ) return {kBowZ - z + 1.0, kBowZ - z + 1.0, kBowZ - z + 1.0};
    const Section s = bodyAt(z);
    double body = superellipse(x, y - s.chine, s.half, s.above, s.below, kDeckRound, kBellyRound);
    // The canopy's base: ahead of the glass it rises out of the deck under the line of sight; under
    // the glass it is flat at the sill, a little wider than the glass's foot; aft of the glass it
    // sinks back into the deck beside the fairing.
    if (z >= kCanopyZ0 && z <= kBaseZ1) {
        double top, half;
        const double deck = s.chine + s.above - 0.15;
        if (z < kGlassZ0) {
            const double t = (z - kCanopyZ0) / (kGlassZ0 - kCanopyZ0), rise = std::sin(0.5 * kPi * t);
            top = std::max(deck, std::min(sightAt(z), lerp(deck, sillAt(kGlassZ0), rise)));
            half = lerp(0.30, glassHalf(kCanopy[0][0]) + 0.14, std::sqrt(rise));
        } else if (z <= kGlassZ1) {
            top = sillAt(z);
            half = glassHalf(z - kCockpitEyeZ) + 0.14;
        } else {
            const double t = (z - kGlassZ1) / (kBaseZ1 - kGlassZ1), fall = t * t * (3 - 2 * t);
            top = lerp(sillAt(kGlassZ1), deck - 0.05, fall);
            half = lerp(glassHalf(kCanopy[std::size(kCanopy) - 1][0]) + 0.14, 0.8, fall);
        }
        body = blend(body, std::max(plinth(x, y, half, top, 0.10), s.chine + 0.5 - y), 0.55);
    }
    // The fairing: from just inside the glass's open end, the canopy's girth falls aft into the deck.
    if (z >= kFairingZ0 && z <= kFairingZ1) {
        const double t = std::pow((z - kFairingZ0) / (kFairingZ1 - kFairingZ0), 0.75), fall = t * t * (3 - 2 * t);
        const double foot = sillAt(kGlassZ1) - 0.02, deck = s.chine + s.above;
        const double base = lerp(foot, deck - 0.70, fall), top = lerp(kCockpitEyeY + kCanopy[std::size(kCanopy) - 1][2] - 0.02, deck - 0.04, fall);
        const double half = lerp(kCanopy[std::size(kCanopy) - 1][1] - 0.03, 0.50, fall);
        body = blend(body, superellipse(x, y - base, half, top - base, base - s.chine - 0.3, lerp(2.0, 2.4, fall), 2.0), lerp(0.30, 0.70, fall));
    }
    const double r = nacelleR(z);
    const double nacelle = r < 1e-3 ? 1e3 : superellipse(std::fabs(x) - nacelleX(z), y - kNacelleY, r, r, r, 2.15, 2.15);
    return {body, nacelle, blend(body, nacelle, 0.80)};
}
double hullField(double x, double y, double z) { return fieldAt(x, y, z).hull; }
// The skin's outward normal at a point on it, from the field. Across the ends of the canopy's
// parts the field jumps along z: there the side that does not jump is taken.
dvec3 hullNormal(const dvec3& p) {
    const double e = 0.004;
    const double gx = hullField(p.x + e, p.y, p.z) - hullField(p.x - e, p.y, p.z), gy = hullField(p.x, p.y + e, p.z) - hullField(p.x, p.y - e, p.z);
    const double f0 = hullField(p.x, p.y, p.z), fp = hullField(p.x, p.y, p.z + e) - f0, fm = f0 - hullField(p.x, p.y, p.z - e);
    const double gz = std::fabs(fp - fm) > 0.004 ? 2.0 * (std::fabs(fp) < std::fabs(fm) ? fp : fm) : fp + fm;
    return normalize(dvec3(gx, gy, gz));
}
// How far the skin is along a ray out of the fuselage's axis at z, at `angle` from straight up
// (positive towards the right); `guess` is where to start looking.
double skinRadius(double angle, double z, double guess = 1.0) {
    const double cx = std::sin(angle), cy = std::cos(angle), y0 = bodyAt(z).chine;
    auto f = [&](double r) { return hullField(cx * r, y0 + cy * r, z); };
    constexpr double kStep = 0.06;
    double lo = std::max(guess, 0.0), hi;
    if (f(lo) < 0) {
        while (f(lo + kStep) < 0 && lo < 12.0) lo += kStep;
        hi = lo + kStep;
    } else {
        while (lo > 0 && f(lo) > 0) lo = std::max(lo - kStep, 0.0);
        if (f(lo) > 0) return 0.0;
        hi = lo + kStep;
    }
    for (int k = 0; k < 24; ++k) (f(0.5 * (lo + hi)) < 0 ? lo : hi) = 0.5 * (lo + hi);
    return 0.5 * (lo + hi);
}
dvec3 skinAt(double angle, double z) {
    const double r = skinRadius(angle, z, 2.0);
    return {std::sin(angle) * r, bodyAt(z).chine + std::cos(angle) * r, z};
}
// The height of the hull's upper or lower skin at (x, z).
double hullTop(double x, double z) {
    double lo = -3.0, hi = 7.0;
    for (int k = 0; k < 40 && hullField(x, hi, z) > 0; ++k) hi -= 0.08;
    lo = hi + 0.08;
    for (int k = 0; k < 24; ++k) (hullField(x, 0.5 * (lo + hi), z) < 0 ? hi : lo) = 0.5 * (lo + hi);
    return 0.5 * (lo + hi);
}
double hullBottom(double x, double z) {
    double lo = -3.0, hi;
    for (int k = 0; k < 80 && hullField(x, lo, z) > 0; ++k) lo += 0.06;
    hi = lo - 0.06;
    for (int k = 0; k < 24; ++k) (hullField(x, 0.5 * (lo + hi), z) < 0 ? lo : hi) = 0.5 * (lo + hi);
    return 0.5 * (lo + hi);
}
// A frame lying on the skin at a point of it: y out of the hull, z aft along the skin, x across.
Frame onSkin(const dvec3& p) {
    Frame f;
    f.o = p;
    f.ay = hullNormal(p);
    f.az = normalize(dvec3(0, 0, 1) - f.ay * f.ay.z);
    f.ax = cross(f.ay, f.az);
    return f;
}
Frame onHull(double x, double z, bool above) { return onSkin({x, above ? hullTop(x, z) : hullBottom(x, z), z}); }
Frame onFlank(double side, double angle, double z) { return onSkin(skinAt(side * angle, z)); }
// A point on a nacelle's skin, at `angle` round it from straight up (positive outwards).
dvec3 onNacelle(double side, double angle, double z) {
    const dvec3 dir(side * std::sin(angle), std::cos(angle), 0);
    double lo = 0.0, hi = 3.0;
    for (int k = 0; k < 30; ++k) {
        const double m = 0.5 * (lo + hi);
        const dvec3 p = dvec3(side * nacelleX(z), kNacelleY, z) + dir * m;
        (hullField(p.x, p.y, p.z) < 0 ? lo : hi) = m;
    }
    return dvec3(side * nacelleX(z), kNacelleY, z) + dir * (0.5 * (lo + hi));
}

// The wings, seen from above: the leading edge runs from the root, inside the nacelle, to the tip;
// the trailing edge comes back to the root, swept a little forwards. Their section is a smooth
// aerofoil, fuller on top, and they droop a little towards the tips.
constexpr double kWingRootX = 2.6, kWingTipX = 8.9, kWingRootLeZ = -3.0, kWingTipLeZ = 10.0, kWingTipTeZ = 13.6, kWingRootTeZ = 16.2;
constexpr double kLeSlope = (kWingTipX - kWingRootX) / (kWingTipLeZ - kWingRootLeZ), kTeSlope = (kWingTipX - kWingRootX) / (kWingRootTeZ - kWingTipTeZ);
constexpr double kWingRootY = 1.30, kWingDroop = 0.035;       // the wing's plane at the root, and its fall per metre outwards
double leadingEdge(double ax) { return kWingRootLeZ + (ax - kWingRootX) / kLeSlope; }
double trailingEdge(double ax) { return kWingRootTeZ - (ax - kWingRootX) / kTeSlope; }
double wingPlane(double ax) { return kWingRootY - kWingDroop * (ax - kWingRootX); }
double wingThickness(double ax) { return lerp(0.62, 0.16, saturate((ax - kWingRootX) / (kWingTipX - kWingRootX))); }
// The height of an aerofoil's upper or lower face at u (share of the chord from the leading edge),
// in thicknesses: round at the nose, thickest a third of the way back, thin at the trailing edge.
double aerofoil(double u, bool upper) {
    u = saturate(u);
    const double t = (0.2969 * std::sqrt(u) - 0.1260 * u - 0.3516 * u * u + 0.2843 * u * u * u - 0.1036 * u * u * u * u) / 0.1;
    return upper ? 0.60 * t : -0.40 * t;
}
// The outline of an aerofoil of the given chord and thickness, from the leading edge over the top
// and back under, with `steps` points on each face, close together round the nose.
std::vector<Point> aerofoilOutline(double lead, double chord, double thick, int steps) {
    std::vector<Point> out;
    for (int k = 0; k <= steps; ++k) {
        const double u = 0.5 * (1.0 - std::cos(kPi * k / steps));
        out.push_back({lead + chord * u, thick * aerofoil(u, true)});
    }
    for (int k = steps - 1; k >= 1; --k) {
        const double u = 0.5 * (1.0 - std::cos(kPi * k / steps));
        out.push_back({lead + chord * u, thick * aerofoil(u, false)});
    }
    return out;
}
// The wing's upper or lower skin at (x, z).
double wingSkin(double x, double z, bool upper) {
    const double ax = std::fabs(x), le = leadingEdge(ax), te = trailingEdge(ax);
    return wingPlane(ax) + wingThickness(ax) * aerofoil((z - le) / (te - le), upper);
}

// ---- What stands on the hull ----

// The engines: {x, y, z of the mouth, radius of the mouth}. Two main ones in the nacelles, a smaller
// one in the tail between them.
constexpr double kEngines[3][4] = {{kShip.engines[0].x, kShip.engines[0].y, kShip.engines[0].z, kShip.engines[0].r},
                                   {kShip.engines[1].x, kShip.engines[1].y, kShip.engines[1].z, kShip.engines[1].r},
                                   {kShip.engines[2].x, kShip.engines[2].y, kShip.engines[2].z, kShip.engines[2].r}};
static_assert(kShip.engineCount == 3 && kShip.engines[2].x == 0.0, "two main engines and the tail engine between them");
// The stabilisers: low, swept, canted outwards from the nacelles' upper outer shoulders.
constexpr double kFinAngle = 0.62, kFinSpan = 2.4, kFinCant = 0.80, kFinRootZ = 11.0, kFinRootChord = 5.4, kFinSweep = 3.3, kFinTipChord = 1.6;
// The winglets: blades that turn down and out from the wing tips.
constexpr double kWingletSpan = 1.25, kWingletCant = 0.60;
constexpr double kDishX = 0.0, kDishZ = 4.0;      // the vertical axis the sensor turns about
// The boarding stairs, on the right flank: a door's width along the ship, the door itself above the
// chine (metres up from it); the stairs are hinged at the chine, under the door, and let down outwards
// at kStairAngle below the horizontal; folded, they turn kStairStow up into the hull and shorten.
constexpr double kDoorZ0 = -11.55, kDoorZ1 = -10.45, kDoorSill = 0.08, kDoorHead = 1.45, kStairAngle = 0.63, kStairStow = 2.88, kStairShort = 0.5;
static_assert(0.5 * (kDoorZ0 + kDoorZ1) == kShip.doorZ, "the door where the walker comes out");
Point stairHinge() {
    const double z = 0.5 * (kDoorZ0 + kDoorZ1);
    return {skinRadius(0.5 * kPi, z, 2.5) - 0.02, bodyAt(z).chine + 0.02};
}
// Hatches on the deck, either side of the middle, each with a handle: {x, z, half width, half length}.
// The livery draws their outlines where the handles are.
constexpr double kHatches[][4] = {{1.20, -9.2, 0.30, 0.42}, {1.55, 1.6, 0.34, 0.55}};
constexpr double kBigHatchZ = 11.4;            // a larger hatch in the middle of the deck aft
// The nose leg's bay and the main legs' bays, under the nacelles.
constexpr double kNoseLegZ = -14.2, kMainLegZ = 9.5;

// The hull: rings of points round the fuselage's axis, station by station, each point found along
// its ray and given the field's normal there; closed at the stern by a flat wall.
void buildHull(MeshBuilder& m, bool fine) {
    std::vector<double> stations;
    const double nose[] = {0.0, 0.01, 0.035, 0.08, 0.14, 0.22, 0.32, 0.45, 0.60, 0.78, 1.0, 1.25, 1.55, 1.9, 2.3};
    for (size_t i = 0; i < std::size(nose); i += fine ? 1 : 2) stations.push_back(kBowZ + nose[i]);
    const double step = fine ? 0.22 : 0.9;
    for (double z = kBowZ + 2.3 + step; z < kSternZ - 0.05; z += step) {
        // Stations just either side of the fairing's start, where the field jumps.
        if (stations.back() < kFairingZ0 - 0.01 && z > kFairingZ0 - 0.01) {
            stations.push_back(kFairingZ0 - 0.01);
            stations.push_back(kFairingZ0);
            if (z < kFairingZ0 + 0.5 * step) continue;
        }
        stations.push_back(z);
    }
    stations.push_back(kSternZ);
    const int rays = fine ? 192 : 40;
    std::vector<std::vector<dvec3>> rings, normals;
    for (double z : stations) {
        std::vector<dvec3> ring(static_cast<size_t>(rays)), normal(static_cast<size_t>(rays));
        const double y0 = bodyAt(z).chine;
        double guess = 1.5;
        for (int i = 0; i <= rays / 2; ++i) {
            const double a = 2 * kPi * i / rays, r = skinRadius(a, z, guess);
            guess = r;
            const dvec3 p(std::sin(a) * r, y0 + std::cos(a) * r, z);
            dvec3 n = r > 1e-4 ? hullNormal(p) : dvec3(0, 0, -1);
            ring[size_t(i)] = p;
            normal[size_t(i)] = n;
            // The left half mirrors the right.
            ring[size_t((rays - i) % rays)] = {-p.x, p.y, p.z};
            normal[size_t((rays - i) % rays)] = {-n.x, n.y, n.z};
        }
        rings.push_back(std::move(ring));
        normals.push_back(std::move(normal));
    }
    // The livery's coordinates: round the girth (0 on top, 1 under the keel, negative on the left),
    // the height above the chine in metres, and how much of the skin is the nacelles'.
    m.extraAt = [](const dvec3& p) {
        const double y0 = bodyAt(p.z).chine;
        const Field f = fieldAt(p.x, p.y, p.z);
        const double girth = std::atan2(p.x, p.y - y0) / kPi;
        return Extra{float(girth), float(p.y - y0), float(saturate(0.5 + (f.body - f.nacelle) / 1.0)), kBodyZone};
    };
    for (size_t s = 0; s + 1 < rings.size(); ++s)
        for (size_t i = 0; i < size_t(rays); ++i) {
            const size_t j = (i + 1) % size_t(rays);
            const dvec3 a = rings[s][i], b = rings[s][j], c = rings[s + 1][j], d = rings[s + 1][i];
            const dvec3 na = normals[s][i], nb = normals[s][j], nc = normals[s + 1][j], nd = normals[s + 1][i];
            m.smoothFace(a, d, c, na, nd, nc, kPaint, kHullPart);
            m.smoothFace(a, c, b, na, nc, nb, kPaint, kHullPart);
        }
    // The stern is closed by a flat wall, from which the tail engine stands out.
    m.extraAt = nullptr;
    m.extra = {0, 0, 0, kPlainZone};
    const std::vector<dvec3>& last = rings.back();
    const dvec3 centre(0, bodyAt(kSternZ).chine, kSternZ);
    for (size_t i = 0; i < last.size(); ++i) m.faceTowards(centre, last[i], last[(i + 1) % last.size()], kPaintDark, kHullPart, {0, 0, 1});
}

// A blade, a wing's or a fin's, along the frame's z axis from its root: x runs along the chord, y
// across its thickness. Its section is the aerofoil; its tip is closed flat.
void buildBlade(MeshBuilder& m, const Frame& f, double span, double rootChord, double tipChord, double sweep, double rootThick, double tipThick, int steps, int points) {
    std::vector<Ring> rings;
    for (int k = 0; k <= steps; ++k) {
        const double q = double(k) / steps;
        rings.push_back({q * span, aerofoilOutline(sweep * q, lerp(rootChord, tipChord, q), lerp(rootThick, tipThick, q), points), 0.0});
    }
    m.loft(rings, kPaint, f, kHullPart, false, true);
}

// An engine: the inside of its nozzle, dark and deep, lined with rings, with a plug in its throat
// and the injector plate behind it, which glow when it runs. A main engine is closed by a ring of
// overlapping petals; the tail engine shows its bell, with its hoops and the struts that hold it.
void buildEngine(MeshBuilder& m, const double* en, bool fine, bool petals) {
    Frame f;
    f.o = {en[0], en[1], 0};
    const double r = en[3], mouth = en[2];
    const int sides = fine ? 64 : 16;
    auto at = [&](double radii) { return mouth - radii * r; };
    const dvec3 axis = f.o;
    m.extraAt = [axis, mouth, r](const dvec3& p) {
        return Extra{float(std::atan2(p.y - axis.y, p.x - axis.x) / (2 * kPi) + 0.5), float(1.0 - (mouth - p.z) / (1.85 * r)), 0.0f, float(r)};
    };
    if (petals) {
        // The petals: each a curved plate with a rib down its back, the ring of them narrowing a
        // little to the mouth.
        const int count = fine ? 24 : 9;
        const double z0 = mouth - 1.30, z1 = mouth + 0.02, r0 = r + 0.10, r1 = r + 0.035;
        for (int k = 0; k < count; ++k) {
            const double a = 2 * kPi * (k + 0.5) / count;
            const dvec3 radial(std::cos(a), std::sin(a), 0), tangent(-std::sin(a), std::cos(a), 0);
            const dvec3 from = axis + radial * r0 + dvec3(0, 0, z0), to = axis + radial * r1 + dvec3(0, 0, z1);
            const dvec3 along = normalize(to - from), out = normalize(cross(along, tangent));
            const double width = (r0 + r1) * kPi / count;
            const dvec3 outward = dot(out, radial) > 0 ? out : -out;
            m.box(Frame{(from + to) * 0.5, tangent, outward, along}, {0.50 * width - 0.004, 0.030, 0.5 * length(to - from)}, 0.010, kDarkSteel, kBellPart);
            if (fine) m.box(Frame{(from + to) * 0.5 + outward * 0.04, tangent, outward, along}, {0.03, 0.02, 0.5 * length(to - from) - 0.10}, 0.008, kDarkSteel, kBellPart);
        }
        // Between the petals and the lip of the liner, a flat ring.
        m.revolve(f, {{mouth, r1 - 0.03}, {mouth, r}}, kDarkSteel, kBellPart, sides);
    } else {
        m.revolve(f, {{at(2.2), 0.62 * r}, {at(1.95), 0.56 * r}, {at(1.7), 0.60 * r}, {at(1.2), 0.74 * r}, {at(0.6), 0.90 * r}, {at(0.15), 0.985 * r}, {at(0.0), r}},
                  kDarkSteel, kBellPart, sides);
    }
    // The liner: it narrows to the throat in steps, each a ring standing out a little.
    if (fine)
        m.revolve(f, {{at(0.0), 0.955 * r}, {at(0.30), 0.905 * r}, {at(0.32), 0.885 * r}, {at(0.36), 0.882 * r}, {at(0.75), 0.80 * r}, {at(0.77), 0.78 * r},
                      {at(0.81), 0.776 * r}, {at(1.20), 0.68 * r}, {at(1.22), 0.66 * r}, {at(1.26), 0.655 * r}, {at(1.60), 0.565 * r}, {at(1.85), 0.50 * r}},
                  kNozzle, kNozzlePart, sides);
    else
        m.revolve(f, {{at(0.0), 0.955 * r}, {at(0.6), 0.86 * r}, {at(1.2), 0.70 * r}, {at(1.7), 0.56 * r}, {at(1.85), 0.50 * r}}, kNozzle, kNozzlePart, sides);
    // The injector plate that closes the throat (third extra number 2, second its radius in radii): a
    // raised ring that carries the rings of injectors (painted), round the plug's foot.
    m.extraAt = [axis, r](const dvec3& p) {
        return Extra{float(std::atan2(p.y - axis.y, p.x - axis.x) / (2 * kPi) + 0.5), float(std::hypot(p.x - axis.x, p.y - axis.y) / r), 2.0f, float(r)};
    };
    m.revolve(f, {{at(1.85), 0.50 * r}, {at(1.85), 0.47 * r}, {at(1.80), 0.45 * r}, {at(1.80), 0.28 * r}, {at(1.85), 0.26 * r}, {at(1.85), 0.0}}, kNozzle, kNozzlePart, sides);
    // The plug in the throat (third extra number 1): the hottest metal of all.
    m.extraAt = [axis, mouth, r](const dvec3& p) {
        return Extra{float(std::atan2(p.y - axis.y, p.x - axis.x) / (2 * kPi) + 0.5), float(1.0 - (mouth - p.z) / (1.85 * r)), 1.0f, float(r)};
    };
    m.revolve(f, {{at(1.85), 0.25 * r}, {at(1.25), 0.20 * r}, {at(0.85), 0.10 * r}, {at(0.72), 0.04 * r}, {at(0.7), 0.0}}, kNozzle, kNozzlePart, fine ? 32 : 8);
    m.extraAt = nullptr;
    m.extra = {0, 0, 0, kPlainZone};
    m.revolve(f, {{at(0.0), r}, {at(-0.03), 0.978 * r}, {at(0.0), 0.955 * r}}, kSteel, kMetalPart, sides);
    if (!fine || petals) return;
    for (double hoop : {0.55, 1.15}) {
        const double radius = r * lerp(0.90, 0.74, (hoop - 0.6) / 0.6) + 0.01;
        m.revolve(f, {{at(hoop) - 0.07, radius}, {at(hoop) - 0.04, radius + 0.045 * r}, {at(hoop) + 0.04, radius + 0.045 * r}, {at(hoop) + 0.07, radius - 0.02}},
                  kSteel, kMetalPart, sides);
    }
    for (int k = 0; k < 6; ++k) {
        const double a = 2 * kPi * (k + 0.5) / 6;
        const dvec3 out(std::cos(a), std::sin(a), 0);
        m.rod(axis + out * (0.98 * r) + dvec3(0, 0, at(2.3)), axis + out * (0.72 * r) + dvec3(0, 0, at(1.55)), 0.035 * r, kSteel, kMetalPart, 8);
    }
}

// The whole ship. `fine` builds everything; otherwise a lighter mesh without the small parts, for a
// ship seen from far and for the shadow it throws. `lamps` receives the lights that glow.
std::vector<ShipVertex> buildShip(bool fine, std::vector<Lamp>* lamps, size_t* canopyStart) {
    MeshBuilder m;
    m.corners = fine ? 4 : 2;
    const int round = fine ? 64 : 16;
    auto plain = [&] {
        m.extraAt = nullptr;
        m.extra = {0, 0, 0, kPlainZone};
    };
    auto lamp = [&](const dvec3& at, Color c, float mode, double size, double phase = 0.0) {
        if (lamps) lamps->push_back({float(at.x), float(at.y), float(at.z), c.r, c.g, c.b, float(size), mode, float(phase)});
    };
    // A small light: a lens on the skin, which glows.
    auto light = [&](const dvec3& lo, const dvec3& hi, Color c, float mode, double size, double phase = 0.0) {
        m.extraAt = nullptr;
        m.extra = {mode, float(phase), 0, 0};
        m.box(lo, hi, 0.03, c, kLightPart);
        lamp((lo + hi) * 0.5, c, mode, size, phase);
        plain();
    };
    // A round lens lying on a frame (y out of the skin), a little domed, in a thin dark rim.
    auto lens = [&](const Frame& f, double radius) {
        const Frame out{f.o, f.ax, f.az, f.ay};
        plain();
        m.revolve(out, {{-0.01, radius + 0.025}, {0.012, radius + 0.022}, {0.012, radius}, {-0.01, radius}}, kDarkSteel, kMetalPart, 24);
        m.revolve(out, {{-0.01, radius}, {0.008, 0.9 * radius}, {0.018, 0.5 * radius}, {0.02, 0.0}}, kGlass, kLensPart, 24);
    };
    // A vent lying flush on a frame: a dark recess across which run thin slats.
    auto vent = [&](const Frame& f, double halfX, double halfZ, int slats) {
        const int corners = m.corners;
        m.corners = 2;
        plain();
        m.box(Frame{f.o + f.ay * 0.004, f.ax, f.ay, f.az}, {halfX, 0.008, halfZ}, 0.006, kPaintDark, kHullPart);
        for (int k = 0; k < slats; ++k) {
            const double z = -halfZ + (2 * halfZ) * (k + 0.5) / slats;
            m.box(Frame{f.o + f.ay * 0.012 + f.az * z, f.ax, f.ay, f.az}, {halfX - 0.02, 0.006, 0.30 * halfZ / slats}, 0.003, kSteel, kMetalPart);
        }
        m.corners = corners;
    };
    // A cluster of steering thrusters set into the skin: a flush dark plate with three round ports.
    auto rcs = [&](const Frame& f) {
        plain();
        const int corners = m.corners;
        m.corners = 3;
        m.box(Frame{f.o + f.ay * 0.002, f.ax, f.ay, f.az}, {0.13, 0.012, 0.36}, 0.012, kPaintDark, kDarkPart);
        m.corners = corners;
        for (int k = -1; k <= 1; ++k) {
            const Frame port{f.o + f.az * (0.22 * k) + f.ay * 0.014, f.ax, f.az, f.ay};
            m.revolve(port, {{0.0, 0.085}, {0.006, 0.085}, {0.006, 0.070}, {-0.04, 0.045}, {-0.04, 0.0}}, kDarkSteel, kDarkPart, 16);
        }
    };
    // A handle let into a hatch: a short bar across a small dark recess.
    auto handle = [&](const Frame& f) {
        plain();
        m.box(Frame{f.o + f.ay * 0.002, f.ax, f.ay, f.az}, {0.09, 0.006, 0.035}, 0.004, kPaintDark, kDarkPart);
        m.rod(f.o + f.ay * 0.012 - f.ax * 0.07, f.o + f.ay * 0.012 + f.ax * 0.07, 0.009, kSteel, kMetalPart, 6);
    };

    buildHull(m, fine);

    // The nacelles' ends: aft of the fuselage, a collar of bare metal round the nozzle, with raised
    // heat rings; its end a dark rim in to the round opening, and inside it a dark sleeve and a
    // ribbed heat ring.
    for (double side : {-1.0, 1.0}) {
        const Frame f{{side * kNacelleX, kNacelleY, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        const double r = kNacelleR + 0.025, z0 = kSternZ - 0.25;
        plain();
        m.revolve(f, {{z0, kNacelleR - 0.05}, {z0 + 0.02, r}, {kNacelleZ1 - 0.25, r}, {kNacelleZ1 - 0.08, r - 0.03}, {kNacelleZ1, r - 0.06}}, kSteel, kMetalPart, round);
        if (fine)
            for (double z : {z0 + 0.32, z0 + 0.62, z0 + 0.92})
                m.revolve(f, {{z - 0.07, r - 0.01}, {z - 0.05, r + 0.025}, {z + 0.05, r + 0.025}, {z + 0.07, r - 0.01}}, kDarkSteel, kMetalPart, round);
        m.revolve(f, {{kNacelleZ1, r - 0.06}, {kNacelleZ1, kShroudR + 0.09}}, kPaintDark, kDarkPart, round);
        m.revolve(f, {{kNacelleZ1, kShroudR}, {kNacelleZ1 - 1.6, kShroudR}}, kDarkSteel, kDarkPart, round);
        m.revolve(f, {{kNacelleZ1, kShroudR + 0.09}, {kNacelleZ1 + 0.10, kShroudR + 0.09}, {kNacelleZ1 + 0.12, kShroudR + 0.06}, {kNacelleZ1 + 0.17, kShroudR + 0.06},
                      {kNacelleZ1 + 0.19, kShroudR + 0.09}, {kNacelleZ1 + 0.27, kShroudR + 0.09}, {kNacelleZ1 + 0.29, kShroudR - 0.01}, {kNacelleZ1, kShroudR - 0.01}},
                  kDarkSteel, kMetalPart, round);
        // Amber marker lights on the collar's outer side, above and below.
        for (double up : {-1.0, 1.0}) {
            const dvec3 at = f.o + dvec3(side * std::sin(1.15) * r, up * std::cos(1.15) * r, kNacelleZ1 - 0.16);
            light(at - dvec3(0.05, 0.05, 0.05), at + dvec3(0.05, 0.05, 0.05), kAmber, kSteadyLamp, 0.5);
        }
    }

    // The wings, their winglets, and at each tip a pod that carries the position light forward (red to
    // port, green to starboard) and a strobe aft.
    for (double side : {-1.0, 1.0}) {
        Frame f;
        f.o = {side * kWingRootX, kWingRootY, 0};
        f.ax = {0, 0, 1};
        f.az = normalize(dvec3(side, -kWingDroop, 0));
        f.ay = normalize(dvec3(side * kWingDroop, 1, 0));
        std::vector<Ring> rings;
        const int steps = fine ? 20 : 4;
        const double stretch = std::sqrt(1 + kWingDroop * kWingDroop);
        for (int k = 0; k <= steps; ++k) {
            const double x = lerp(kWingRootX, kWingTipX, double(k) / steps), le = leadingEdge(x), te = trailingEdge(x);
            rings.push_back({(x - kWingRootX) * stretch, aerofoilOutline(le, te - le, wingThickness(x), fine ? 28 : 6), 0.0});
        }
        m.extraAt = [side](const dvec3& p) {
            const double ax = std::fabs(p.x), le = leadingEdge(ax), te = trailingEdge(ax);
            return Extra{float((p.z - le) / (te - le)), float((ax - kWingRootX) / (kWingTipX - kWingRootX)), float(side), kWingZone};
        };
        m.loft(rings, kPaint, f, kHullPart, false, true);
        // The winglet, turned down and out.
        Frame w;
        w.o = {side * (kWingTipX - 0.02), wingPlane(kWingTipX), kWingTipLeZ + 0.45};
        w.ax = {0, 0, 1};
        w.az = {side * std::sin(kWingletCant), -std::cos(kWingletCant), 0};
        w.ay = {side * std::cos(kWingletCant), std::sin(kWingletCant), 0};
        const double rootChord = kWingTipTeZ - kWingTipLeZ - 0.55;
        m.extraAt = [w, side, rootChord](const dvec3& p) {
            const double q = saturate(dot(p - w.o, w.az) / kWingletSpan);
            return Extra{float((dot(p - w.o, w.ax) - 1.7 * q) / lerp(rootChord, 1.3, q)), float(q), float(2 * side), kFinZone};
        };
        buildBlade(m, w, kWingletSpan, rootChord, 1.3, 1.7, 0.15, 0.07, fine ? 6 : 2, fine ? 14 : 4);
        plain();
        const double y = wingPlane(kWingTipX);
        const Frame pod{{side * (kWingTipX + 0.02), y, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        m.revolve(pod, {{kWingTipLeZ + 0.40, 0.13}, {kWingTipLeZ + 1.0, 0.15}, {kWingTipTeZ - 0.4, 0.15}, {kWingTipTeZ, 0.10}}, kPaint, kHullPart, fine ? 24 : 6);
        m.extra = {kSteadyLamp, 0, 0, 0};
        m.revolve(pod, {{kWingTipLeZ + 0.10, 0.0}, {kWingTipLeZ + 0.15, 0.07}, {kWingTipLeZ + 0.26, 0.115}, {kWingTipLeZ + 0.40, 0.13}}, side < 0 ? kRed : kGreen, kLightPart, fine ? 24 : 6);
        lamp({side * (kWingTipX + 0.1), y, kWingTipLeZ + 0.2}, side < 0 ? kRed : kGreen, kSteadyLamp, 0.9);
        m.extra = {kStrobeLamp, 0, 0, 0};
        m.revolve(pod, {{kWingTipTeZ, 0.10}, {kWingTipTeZ + 0.18, 0.07}, {kWingTipTeZ + 0.26, 0.0}}, kWhite, kLightPart, fine ? 24 : 6);
        lamp({side * (kWingTipX + 0.1), y, kWingTipTeZ + 0.22}, kWhite, kStrobeLamp, 2.2);
        plain();
        // Under the wing, on a slender pylon, a long round pod: sensors and fuel.
        {
            constexpr double kPodX = 6.0, kPodDrop = 0.62;
            const double top = wingSkin(kPodX, 7.0, false), y = top - kPodDrop;
            const Frame pod{{side * kPodX, y, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            const int sides = fine ? 32 : 8;
            m.revolve(pod, {{2.7, 0.0}, {2.78, 0.07}, {3.0, 0.15}, {3.5, 0.25}, {4.2, 0.32}, {5.0, 0.36}, {9.9, 0.36}, {10.6, 0.31}, {11.1, 0.22}, {11.3, 0.12}, {11.3, 0.0}},
                      kPaint, kHullPart, sides);
            if (fine) m.revolve(pod, {{5.4, 0.360}, {5.4, 0.364}, {5.55, 0.364}, {5.55, 0.360}}, kPaint, kAccentPart, sides);
            // The pylon: a thin aerofoil standing between the pod and the wing.
            std::vector<Ring> pylon;
            for (double h : {0.0, 1.0}) {
                const double yy = lerp(y + 0.30, top + 0.06, h);
                Ring ring{yy, aerofoilOutline(6.0 - 0.4 * h, 2.6 + 0.6 * h, 0.13, fine ? 10 : 3), 0.0};
                pylon.push_back(ring);
            }
            m.loft(pylon, kPaint, Frame{{side * kPodX, 0, 0}, {0, 0, 1}, {1, 0, 0}, {0, 1, 0}}, kHullPart, false, false);
            if (fine) {
                m.revolve(pod, {{11.3, 0.12}, {11.42, 0.10}, {11.42, 0.0}}, kDarkSteel, kMetalPart, 16);
                lens(Frame{{side * kPodX, y - 0.355, 4.4}, {1, 0, 0}, {0, -1, 0}, {0, 0, 1}}, 0.07);
            }
        }
        // Under the wing, the fairings of the tracks its flaps run on.
        for (double x : {5.2, 7.2}) {
            if (!fine) break;
            std::vector<Ring> track;
            const double te = trailingEdge(x);
            const double shape[][3] = {{-2.6, 0.02, 0.02}, {-2.2, 0.06, 0.06}, {-1.6, 0.09, 0.10}, {-0.8, 0.11, 0.13}, {0.0, 0.09, 0.09}, {0.35, 0.05, 0.04}, {0.5, 0.01, 0.01}};
            for (const auto& s : shape) {
                const double z = te + s[0];
                track.push_back(rectangle(z, side * x, wingSkin(x, std::min(z, te - 0.05), false) - 0.6 * s[2], s[1], s[2], 0.95 * s[1]));
            }
            const int corners = m.corners;
            m.corners = 6;
            m.loft(track, kPaintDark, Frame{}, kHullPart, true, true);
            m.corners = corners;
        }
        // A landing light under each side of the bow.
        const dvec3 under(side * 2.2, hullBottom(2.2, -7.0) - 0.02, -7.0);
        light(under - dvec3(0.16, 0.03, 0.10), under + dvec3(0.16, 0.03, 0.10), kWhite, kLandingLamp, 1.8);
    }

    // The stabilisers on the nacelles' upper outer shoulders, and a ventral fin under each.
    for (double side : {-1.0, 1.0}) {
        Frame fin;
        fin.o = onNacelle(side, kFinAngle, kFinRootZ + 0.5 * kFinRootChord) - dvec3(side * std::sin(kFinAngle), std::cos(kFinAngle), 0) * 0.06;
        fin.o.z = kFinRootZ;
        fin.ax = {0, 0, 1};
        fin.az = {side * std::sin(kFinCant), std::cos(kFinCant), 0};
        fin.ay = cross(fin.az, fin.ax);
        m.extraAt = [fin, side](const dvec3& p) {
            const double q = saturate(dot(p - fin.o, fin.az) / kFinSpan);
            return Extra{float((dot(p - fin.o, fin.ax) - kFinSweep * q) / lerp(kFinRootChord, kFinTipChord, q)), float(q), float(side), kFinZone};
        };
        buildBlade(m, fin, kFinSpan, kFinRootChord, kFinTipChord, kFinSweep, 0.32, 0.10, fine ? 8 : 2, fine ? 18 : 4);
        plain();
        // A white light at the top of each stabiliser's trailing edge.
        const dvec3 tip = fin.at(kFinSweep + kFinTipChord - 0.08, 0, kFinSpan - 0.02);
        light(tip - dvec3(0.05, 0.06, 0.06), tip + dvec3(0.05, 0.06, 0.10), kWhite, kSteadyLamp, 0.9);
        Frame ventral;
        ventral.o = onNacelle(side, kPi - 0.55, 13.0) - dvec3(side * std::sin(0.55), -std::cos(0.55), 0) * 0.05;
        ventral.o.z = 12.6;
        ventral.ax = {0, 0, 1};
        ventral.az = {side * std::sin(0.5), -std::cos(0.5), 0};
        ventral.ay = cross(ventral.az, ventral.ax);
        m.extraAt = [ventral, side](const dvec3& p) {
            const double q = saturate(dot(p - ventral.o, ventral.az) / 1.05);
            return Extra{float((dot(p - ventral.o, ventral.ax) - 2.2 * q) / lerp(4.2, 1.6, q)), float(q), float(3 * side), kFinZone};
        };
        buildBlade(m, ventral, 1.05, 4.2, 1.6, 2.2, 0.22, 0.08, fine ? 4 : 1, fine ? 12 : 3);
        plain();
        if (fine) {
            // On top of the nacelle, a vent over the heat exchangers; on its outer flank, steering
            // thrusters aft.
            vent(onSkin(onNacelle(side, 0.0, 6.6)), 0.26, 0.70, 10);
            rcs(onSkin(onNacelle(side, 1.45, 15.6)));
        }
    }
    for (int e = 0; e < 3; ++e) buildEngine(m, kEngines[e], fine, e < 2);
    plain();
    {
        // The tail engine's shroud, out of the stern between the nacelles, and a white light above it.
        const Frame f{{0, kEngines[2][1], 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        m.revolve(f, {{kSternZ - 0.3, 0.98}, {kSternZ + 0.5, 0.96}, {kSternZ + 1.0, 0.90}, {kSternZ + 1.18, 0.80}, {kSternZ + 1.22, 0.70}, {kSternZ + 1.22, 0.52}},
                  kSteel, kMetalPart, round);
        const dvec3 at(0, hullTop(0, kSternZ - 0.2) - 0.05, kSternZ - 0.1);
        light(at - dvec3(0.08, 0.05, 0.03), at + dvec3(0.08, 0.05, 0.03), kWhite, kSteadyLamp, 0.8);
    }

    // The docking ring on the deck, with its hatch and four latches.
    {
        const Frame f{{0, hullTop(0.95, -4.5) - 0.06, -4.5}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
        m.revolve(f, {{0.0, 1.10}, {0.08, 1.08}, {0.12, 1.02}, {0.12, 0.82}, {0.08, 0.78}}, kSteel, kMetalPart, round);
        m.revolve(f, {{0.08, 0.78}, {0.08, 0.0}}, kPaint, kHullPart, round);
        if (fine)
            for (int k = 0; k < 4; ++k) {
                const double a = kPi / 4 + k * kPi / 2;
                const dvec3 at = f.at(0.92 * std::cos(a), 0.92 * std::sin(a), 0.13);
                m.box(at - dvec3(0.06, 0.02, 0.06), at + dvec3(0.06, 0.02, 0.06), 0.012, kDarkSteel, kMetalPart);
            }
    }

    if (fine) {
        // Steering thrusters at the bow, either side and on top, and two probes at the nose.
        for (double side : {-1.0, 1.0}) {
            rcs(onFlank(side, 1.30, -19.4));
            const dvec3 root = skinAt(side * 1.75, -21.6);
            m.rod(root - dvec3(side * 0.05, 0, 0), root + dvec3(side * 0.12, -0.02, -0.14), 0.022, kSteel, kMetalPart, 10);
            m.rod(root + dvec3(side * 0.12, -0.02, -0.14), root + dvec3(side * 0.12, -0.02, -0.95), 0.015, kSteel, kMetalPart, 10);
            // Sensor windows either side of the chin, and on the cheeks behind the nose.
            lens(onFlank(side, 2.05, -20.6), 0.07);
            lens(onFlank(side, 1.15, -17.0), 0.05);
        }
        {
            const Frame bow = onHull(0, -20.6, true);
            rcs(Frame{bow.o, bow.az, bow.ay, -bow.ax});
        }
        // Hatches on the deck, with their handles; a larger one aft in the middle.
        for (double side : {-1.0, 1.0})
            for (const auto& h : kHatches) handle(onHull(side * h[0], h[1] + h[3] - 0.12, true));
        handle(onHull(0, kBigHatchZ + 0.55, true));
        // Vents over the machinery aft, either side of the deck.
        for (double side : {-1.0, 1.0}) vent(onHull(side * 1.05, 13.4, true), 0.26, 1.0, 12);
        // Small vents on the flanks behind the cockpit.
        for (double side : {-1.0, 1.0}) vent(onFlank(side, 1.22, -8.2), 0.10, 0.36, 5);
        // Sensors: a dark dome under the chin, and two small ones on the deck.
        {
            const Frame chin{{0, hullBottom(0, -17.6) + 0.04, -17.6}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
            m.revolve(chin, {{0.0, 0.40}, {0.05, 0.40}, {0.05, 0.36}, {0.14, 0.33}, {0.23, 0.25}, {0.29, 0.13}, {0.31, 0.0}}, kGlass, kLensPart, 40);
            m.revolve(chin, {{-0.02, 0.46}, {0.06, 0.44}, {0.06, 0.40}, {-0.02, 0.40}}, kDarkSteel, kMetalPart, 40);
            for (double z : {-1.9, 14.6}) {
                const Frame dome{{0, hullTop(0, z) - 0.03, z}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
                m.revolve(dome, {{0.0, 0.24}, {0.03, 0.24}, {0.03, 0.20}, {0.0, 0.20}}, kDarkSteel, kMetalPart, 28);
                m.revolve(dome, {{0.0, 0.20}, {0.06, 0.19}, {0.12, 0.14}, {0.16, 0.07}, {0.175, 0.0}}, kGlass, kLensPart, 28);
            }
        }
        // Aerials: two blades on the deck, one under the bow, each on a small base, and a whip.
        auto aerial = [&](const Frame& f, double height, Color c, float part) {
            plain();
            m.box(Frame{f.o, f.ax, f.ay, f.az}, {0.07, 0.015, 0.34}, 0.01, kPaintDark, kDarkPart);
            const Frame up{f.o + f.ay * 0.01 - f.az * 0.22, f.ax, f.az, f.ay};
            std::vector<Ring> blade;
            for (int k = 0; k <= 4; ++k) {
                const double q = k / 4.0;
                blade.push_back({q * height, aerofoilOutline(0.45 * q * q, lerp(0.46, 0.14, q), lerp(0.045, 0.02, q), 8), 0.0});
            }
            m.loft(blade, c, up, part, false, true);
        };
        for (double z : {0.6, 9.4}) aerial(onHull(0, z, true), 0.40, kPaint, kHullPart);
        {
            const Frame b = onHull(0, -8.0, false);
            aerial(b, 0.34, kPaintDark, kHullPart);
        }
        m.rod({0.30, hullTop(0.30, 7.2) - 0.05, 7.2}, {0.30, hullTop(0.30, 7.2) + 1.45, 7.6}, 0.012, kSteel, kMetalPart, 8);
        m.revolve(Frame{{0.30, hullTop(0.30, 7.2) - 0.02, 7.2}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}}, {{0.0, 0.06}, {0.03, 0.05}, {0.05, 0.02}, {0.05, 0.0}}, kDarkSteel, kMetalPart, 12);
    }
    {
        // The sensor: a bar that turns on a short mast (the shader turns it).
        const double y = hullTop(0, kDishZ) - 0.03;
        const Frame f{{kDishX, y, kDishZ}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
        m.revolve(f, {{0.0, 0.20}, {0.04, 0.20}, {0.08, 0.075}, {0.36, 0.065}, {0.40, 0.12}, {0.45, 0.12}, {0.45, 0.0}}, kSteel, kMetalPart, fine ? 24 : 8);
        const int corners = m.corners;
        m.corners = fine ? 6 : 2;
        m.box({kDishX - 0.82, y + 0.46, kDishZ - 0.075}, {kDishX + 0.82, y + 0.74, kDishZ + 0.075}, 0.06, kPaint, kDishPart);
        m.box({kDishX - 0.30, y + 0.50, kDishZ + 0.07}, {kDishX + 0.30, y + 0.70, kDishZ + 0.15}, 0.03, kPaintDark, kDishPart);
        m.corners = corners;
    }
    {
        // Red beacons above and below, which flash in turn.
        const Frame up{{0, hullTop(0, -1.0) - 0.03, -1.0}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
        m.extra = {kBeaconLamp, 0.0f, 0, 0};
        m.revolve(up, {{0.0, 0.11}, {0.07, 0.10}, {0.13, 0.06}, {0.15, 0.0}}, kRed, kLightPart, 16);
        lamp(up.at(0, 0, 0.12), kRed, kBeaconLamp, 2.4, 0.0);
        const Frame down{{0, hullBottom(0, 5.0) + 0.03, 5.0}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
        m.extra = {kBeaconLamp, 0.5f, 0, 0};
        m.revolve(down, {{0.0, 0.11}, {0.07, 0.10}, {0.13, 0.06}, {0.15, 0.0}}, kRed, kLightPart, 16);
        lamp(down.at(0, 0, 0.12), kRed, kBeaconLamp, 2.4, 0.5);
        plain();
    }

    // Landing gear: one leg under the bow, one under each nacelle.
    const dvec3 noseLeg(0, hullBottom(0, kNoseLegZ) + 0.10, kNoseLegZ);
    buildLeg(m, noseLeg, -1.0, fine);
    for (double side : {-1.0, 1.0}) buildLeg(m, {side * kNacelleX, kNacelleBottom + 0.14, kMainLegZ}, 1.0, fine);
    {
        // A landing light on the bow leg.
        m.extra = {float(noseLeg.y), float(noseLeg.z), -1.0f, 1.0f};
        const dvec3 at = noseLeg + dvec3(0, -0.45, -0.22);
        m.box(at - dvec3(0.11, 0.09, 0.05), at + dvec3(0.11, 0.09, 0.05), 0.03, kWhite, kGearPart);
        lamp(at + dvec3(0, 0, -0.08), kWhite, kLandingLamp, 1.8);
    }

    // The boarding stairs, as they stand let down: two beams, treads, hand rails, a landing at the foot,
    // and under them the skin that closes the door.
    {
        m.extraAt = nullptr;
        m.extra = {0, 0, 0, 0};
        const Point hinge = stairHinge();
        const double zm = 0.5 * (kDoorZ0 + kDoorZ1), half = 0.5 * (kDoorZ1 - kDoorZ0);
        const dvec3 top(hinge[0], hinge[1], zm), dir(std::cos(kStairAngle), -std::sin(kStairAngle), 0), normal(std::sin(kStairAngle), std::cos(kStairAngle), 0);
        const double length = (hinge[1] - kGroundY) / std::sin(kStairAngle);
        for (double side : {-1.0, 1.0}) {
            const dvec3 edge(0, 0, side * (half - 0.03));
            m.box(Frame{top + dir * (0.5 * length) + edge, {0, 0, 1}, normal, dir}, {0.03, 0.09, 0.5 * length}, 0.012, kSteel, kRampPart);
            if (!fine) continue;
            const dvec3 rail(0, 0.95, 0);
            m.rod(top + dir * 0.35 + edge + rail, top + dir * (length - 0.15) + edge + rail, 0.024, kChrome, kRampPart, 8);
            for (double s : {0.35, 0.36 * length, 0.68 * length, length - 0.15}) m.rod(top + dir * s + edge, top + dir * s + edge + rail, 0.018, kSteel, kRampPart, 6);
        }
        const int treads = fine ? int(std::round((hinge[1] - kGroundY) / 0.19)) : 5;
        for (int k = 1; k < treads; ++k) {
            const dvec3 at = top + dir * (length * k / treads);
            m.box(at - dvec3(0.15, 0.02, half - 0.06), at + dvec3(0.15, 0.02, half - 0.06), 0.008, kSteel, kRampPart);
        }
        const dvec3 foot = top + dir * length;
        m.box(foot + dvec3(-0.05, 0.0, -half), foot + dvec3(0.55, 0.05, half), 0.015, kDarkSteel, kRampPart);
        m.box(Frame{top + dir * (0.5 * length) - normal * 0.105, {0, 0, 1}, normal, dir}, {half, 0.012, 0.5 * length}, 0.0, kPaintDark, kRampPart);
    }

    // The canopy's glass, its frames painted on by the shader where the cockpit's struts stand. It
    // comes last, to be left out when the ship is seen from the pilot's seat.
    if (canopyStart) *canopyStart = m.verts.size();
    {
        std::vector<Ring> rings;
        for (const auto& c : kCanopy) {
            const double foot = glassFoot(c[0]);
            rings.push_back(trapeze(kCockpitEyeZ + c[0], kCockpitEyeY + 0.5 * (c[2] + foot), c[3], c[1], 0.5 * (c[2] - foot), c[4]));
        }
        plain();
        const int corners = m.corners;
        m.corners = fine ? 10 : 3;
        m.loft(rings, kGlass, Frame{}, kGlassPart, true, false);
        m.corners = corners;
    }

    m.smooth();
    return std::move(m.verts);
}

// The livery, painted by zone (see ShipModel::plating). There are no plates laid at random: the
// seams are drawn one by one where the panels of such a hull would meet, and the paint is even.
const char* kPlating = R"(
        joint = vec2(1.0, 0.5);
        paint = kModernWhite;
        sheen = 0.22;
        float seam = 0.0;                      // seams between panels, finer than the other lines
        if (zone < 0.5) {
            // The hull. g runs round the girth (0 along the top, 1 under the keel, negative on the
            // left); h is the height above the chine (metres); nac how much of the skin is a nacelle's.
            float g = vExtra.x, h = vExtra.y, nac = vExtra.z, ax = abs(P.x), ag = abs(g);
            float r = length(vec2(P.x, h));                          // metres out from the fuselage's axis
            bool topSide = nModel.y > 0.55, flankSide = abs(nModel.x) > 0.45 && nModel.y > -0.5;
            // Graphite underneath, under a waterline that rises a little to the chin, with a thin
            // orange line along it on the flanks.
            float water = WATERLINE + 0.16 * smoothstep(-17.0, -22.8, P.z);
            float under = 1.0 - above(water, P.y);
            paint = mix(paint, kUnderside, under);
            sheen = mix(sheen, 0.40, under);
            float pin = between(water + 0.05, water + 0.09, P.y) * above(-21.6, P.z) * (1.0 - above(16.2, P.z));
            paint = mix(paint, kAccentPaint, pin);
            // The nose's tip graphite, cut square; a matt glare shield ahead of the windscreen.
            float tip = 1.0 - above(-22.9, P.z);
            float shield = (1.0 - above(mix(0.10, 0.92, smoothstep(-21.0, CANOPY_FRONT, P.z)), ax)) * above(-21.0, P.z) * (1.0 - above(CANOPY_FRONT + 0.3, P.z)) * step(0.3, nModel.y);
            paint = mix(paint, kGraphite, max(tip, shield));
            sheen = mix(sheen, 0.75, shield);
            lines = max(lines, stroke(P.z + 22.9, 0.005) * near);
            // Seams round the girth: the nose cone, ahead of the docking ring, either side of the
            // nacelles' front, and over the stern.
            seam = max(seam, stroke(P.z + 20.4, 0.006) * (1.0 - step(0.6, nac)));
            seam = max(seam, stroke(P.z + 6.3, 0.005) * (1.0 - step(0.6, nac)));
            seam = max(seam, stroke(P.z - 3.4, 0.005));
            seam = max(seam, stroke(P.z - 10.4, 0.005));
            // Along the deck: the shoulders' seams, and a long panel down its middle aft.
            seam = max(seam, stroke((ag - 0.22) * r * 3.1416, 0.005) * between(-20.4, -6.3, P.z) * (1.0 - step(0.3, nac)) * step(0.0, h - 0.4));
            // A graphite panel down the middle of the deck aft, edged with a thin orange line.
            seam = max(seam, stroke(h - 0.02, 0.005) * between(-20.4, -6.3, P.z) * step(0.45, abs(nModel.x)));
            // Flush fasteners in a row behind the nose cone's seam and either side of the seams aft.
            float around = g * 3.1416 * r;
            float rowZ = abs(P.z + 20.4 - 0.06) < 0.1 ? -20.34 : (abs(P.z - 3.4) < 0.15 ? 3.4 + 0.06 * sign(P.z - 3.4) : 10.4 + 0.06 * sign(P.z - 10.4));
            rivet = length(vec2((fract(around / 0.14) - 0.5) * 0.14, P.z - rowZ)) + 0.075;
            float spine = roundBox(vec2(P.x, P.z - 6.0), vec2(0.78, 8.6), 0.40);
            float onSpine = (1.0 - above(0.0, spine)) * step(0.3, nModel.y);
            paint = mix(paint, kGraphite * 1.5, onSpine);
            sheen = mix(sheen, 0.30, onSpine);
            paint = mix(paint, kAccentPaint, between(0.05, 0.085, spine) * step(0.3, nModel.y));
            if (topSide && under < 0.5) {
                // Hatches on the deck, with a red line by each handle; a larger one aft in the middle.
                for (int k = 0; k < 2; ++k) {
                    vec4 hh = k == 0 ? HATCH_A : HATCH_B;
                    float hatch = roundBox(vec2(ax - hh.x, P.z - hh.y), hh.zw, 0.07);
                    lines = max(lines, stroke(hatch, 0.006));
                    paint = mix(paint, kAccentPaint, between(hh.w - 0.05, hh.w - 0.03, P.z - hh.y) * step(abs(ax - hh.x), 0.06));
                }
                float big = roundBox(vec2(P.x, P.z - BIG_HATCH_Z), vec2(0.42, 0.68), 0.10);
                lines = max(lines, stroke(big, 0.006) + stroke(big + 0.05, 0.004) * 0.6);
                // NACA intakes on the nacelles' shoulders: flush scoops that widen aft, dark inside,
                // with a lip at their back.
                float u = clamp((P.z + 3.6) / 3.0, 0.0, 1.0), wd = mix(0.05, 0.30, u * u * (3.0 - 2.0 * u));
                float duct = roundBox(vec2(abs(ax - 2.48) - 0.0, P.z + 2.1), vec2(wd, 1.5), 0.04) ;
                float inDuct = (1.0 - above(0.0, duct)) * step(0.55, nModel.y);
                paint = mix(paint, kGraphite, inDuct);
                sheen = mix(sheen, 0.55, inDuct);
                relief -= 0.05 * inDuct * u;
                lines = max(lines, stroke(duct, 0.006) * step(0.55, nModel.y));
            }
            if (flankSide && under < 0.5) {
                // Access panels on the flanks: an avionics bay behind the nose, a service panel
                // ahead of the nacelles, a fuelling point on the left.
                float bay = roundBox(vec2(P.z + 16.4, h - 0.55), vec2(0.55, 0.26), 0.06);
                float service = roundBox(vec2(P.z + 4.6, h - 0.62), vec2(0.70, 0.30), 0.08);
                seam = max(seam, stroke(bay, 0.005) + stroke(service, 0.005) * (1.0 - step(0.3, nac)));
                float fuel = length(vec2(P.z + 7.6, h - 0.45));
                lines = max(lines, stroke(fuel - 0.13, 0.005) * step(P.x, 0.0));
                paint = mix(paint, kGraphite, step(P.x, 0.0) * (1.0 - above(0.0, roundBox(vec2(P.z + 7.6, h - 0.70), vec2(0.16, 0.035), 0.01))));
                // Small placards by the steering thrusters at the bow.
                paint = mix(paint, kAccentPaint * 0.9, (1.0 - above(0.0, roundBox(vec2(P.z + 18.75, h - 0.30), vec2(0.10, 0.03), 0.01))));
                paint = mix(paint, kAccentPaint, (1.0 - above(0.09, fuel)) * step(P.x, 0.0));
                // On the nacelles' flanks, a long access panel aft.
                float cover = roundBox(vec2(P.z - 13.2, P.y - NACELLE_Y), vec2(1.6, 0.34), 0.10);
                seam = max(seam, stroke(cover, 0.005) * step(0.7, nac));
                if (P.x > 0.0) {
                    // The door, a window in it, and a red handle under the window.
                    float door = roundBox(vec2(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1), h - 0.5 * (DOOR_SILL + DOOR_HEAD)), vec2(0.5 * (DOOR_Z1 - DOOR_Z0), 0.5 * (DOOR_HEAD - DOOR_SILL)), 0.12);
                    lines = max(lines, stroke(door, 0.010));
                    lines = max(lines, stroke(door - 0.08, 0.004) * 0.7);
                    float inDoor = 1.0 - above(0.0, door);
                    doorway = inDoor * smoothstep(0.03, 0.15, uRamp);
                    float port = roundBox(vec2(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1), h - 1.00), vec2(0.17, 0.12), 0.07);
                    pane = max(pane, 1.0 - above(0.0, port));
                    paint = mix(paint, vec3(0.55, 0.03, 0.02), inDoor * between(0.70, 0.74, h) * step(abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1)), 0.18));
                    // Yellow and black stripes on the sill, and a small placard beside the door.
                    paint = mix(paint, hazard(P.z + h), between(DOOR_SILL - 0.11, DOOR_SILL - 0.03, h) * step(abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1)), 0.5 * (DOOR_Z1 - DOOR_Z0)));
                    paint = mix(paint, kGraphite, (1.0 - above(0.0, roundBox(vec2(P.z - DOOR_Z1 - 0.32, h - 0.95), vec2(0.12, 0.05), 0.01))));
                }
                // The registration, on both sides of the bow.
                vec2 uv = vec2((P.x > 0.0 ? -12.1 - P.z : P.z + 14.0) / 1.9, (h - 0.20) / 0.46);
                paint = mix(paint, kGraphite, number(uv));
            }
            // Orange rings round the nacelles where their fairings end, and their noses' seams.
            paint = mix(paint, kAccentPaint, between(1.10, 1.26, P.z) * above(0.75, nac) * (1.0 - under));
            seam = max(seam, stroke(P.z - 1.0, 0.005) * above(0.6, nac));
            if (under > 0.5) {
                // Underneath: the doors of the legs' bays, and a long panel down the keel.
                float nose = roundBox(vec2(P.x, P.z - NOSE_LEG_Z), vec2(0.62, 0.80), 0.08);
                float mains = roundBox(vec2(ax - NACELLE_X, P.z - MAIN_LEG_Z), vec2(0.62, 0.80), 0.08);
                lines = max(lines, stroke(min(nose, mains), 0.007));
                lines = max(lines, stroke(P.x, 0.004) * step(abs(P.x), 0.65) * (between(NOSE_LEG_Z - 0.8, NOSE_LEG_Z + 0.8, P.z)));
                lines = max(lines, stroke(ax - NACELLE_X, 0.004) * between(MAIN_LEG_Z - 0.8, MAIN_LEG_Z + 0.8, P.z));
                float keel = roundBox(vec2(P.x, P.z + 2.0), vec2(0.9, 9.0), 0.3);
                seam = max(seam, stroke(keel, 0.005) * step(nModel.y, -0.6));
            }
        } else if (zone < 1.5) {
            paint *= vCol;
            if (vCol.r < 0.5) paint = kGraphite * 1.6;
        } else if (zone < 2.5) {
            // A fin (vExtra.z: its side; twice that for a winglet, three times for a ventral fin): a dark
            // leading edge, its tip in colour over a thin line, the rudder.
            float c = vExtra.x, q = vExtra.y, kind = abs(vExtra.z);
            if (kind > 2.5) paint = kUnderside;
            paint = mix(paint, kGraphite * 1.6, 1.0 - above(0.04, c));
            paint = mix(paint, kGraphite, between(0.80, 0.82, q) * step(kind, 2.5));
            paint = mix(paint, kAccentPaint, above(0.84, q) * step(kind, 2.5));
            if (kind < 1.5) {
                lines = max(lines, stroke((c - 0.70) * 4.0, 0.006) * between(0.08, 0.80, q));
                lines = max(lines, stroke((q - 0.08) * FIN_SPAN, 0.006) * step(0.70, c));
            }
        } else {
            // A wing: graphite underneath, a dark leading edge, an orange band near the tip, the
            // moving surfaces at the trailing edge, and a walkway marked out by the root.
            float u = vExtra.x, q = vExtra.y, ax = abs(P.x);
            float chord = mix(WING_ROOT_CHORD, WING_TIP_CHORD, q), fromLe = u * chord, toTe = (1.0 - u) * chord;
            float below = 1.0 - above(-0.2, nModel.y);
            paint = mix(paint, kUnderside, below);
            sheen = mix(sheen, 0.40, below);
            paint = mix(paint, kGraphite * 1.5, 1.0 - above(0.45, fromLe));
            sheen = mix(sheen, 0.45, 1.0 - above(0.45, fromLe));
            paint = mix(paint, kAccentPaint, between(0.80, 0.85, q) * (1.0 - below));
            paint = mix(paint, kGraphite * 1.4, above(0.97, q));
            float surfaces = between(0.30, 0.93, q);
            lines = max(lines, surfaces * stroke(toTe - 1.35, 0.006));
            lines = max(lines, step(toTe, 1.35) * (stroke((q - 0.30) * 6.3, 0.006) + stroke((q - 0.62) * 6.3, 0.006) + stroke((q - 0.93) * 6.3, 0.006)));
            seam = max(seam, stroke(fromLe - 0.45, 0.005) * (1.0 - below));
            seam = max(seam, stroke((q - 0.45) * 6.3, 0.005) * step(fromLe, chord - 1.35));
            float walk = roundBox(vec2(fromLe - 0.5 * chord, (q - 0.17) * 6.3), vec2(2.4, 0.35), 0.05);
            lines = max(lines, (1.0 - below) * stroke(walk, 0.008) * 0.8);
        }
        // The seams are fine, and fainter from far.
        lines = max(lines, seam * (0.45 + 0.55 * near));
)";

}  // namespace

ShipModel buildModernShip() {
    ShipModel s;
    s.fine = buildShip(true, &s.lamps, &s.canopyStart);
    s.light = buildShip(false, nullptr, nullptr);
    const Point hinge = stairHinge();
    s.stairHingeX = hinge[0];
    s.stairHingeY = hinge[1];
    s.stairAngle = kStairAngle;
    s.stairStow = kStairStow;
    s.stairShort = kStairShort;
    s.dishX = kDishX;
    s.dishZ = kDishZ;
    s.livery = {{"LE_SLOPE", kLeSlope}, {"WING_ROOT_CHORD", kWingRootTeZ - kWingRootLeZ}, {"WING_TIP_CHORD", kWingTipTeZ - kWingTipLeZ},
                {"CANOPY_FRONT", kGlassZ0}, {"DOOR_Z0", kDoorZ0}, {"DOOR_Z1", kDoorZ1}, {"DOOR_SILL", kDoorSill}, {"DOOR_HEAD", kDoorHead},
                {"FIN_SPAN", kFinSpan}, {"WATERLINE", 0.95}, {"NACELLE_X", kNacelleX}, {"NACELLE_Y", kNacelleY}, {"NOSE_LEG_Z", kNoseLegZ},
                {"MAIN_LEG_Z", kMainLegZ}, {"BIG_HATCH_Z", kBigHatchZ},
                // The canopy's frames dark; no plates of odd shades, little wear; the nozzles dark
                // and deep, the sun reaching little into them.
                {"GLASS_FRAME_DARK", 1.0}, {"GROOVE_DEPTH", 0.0}, {"ODD_PANELS", 0.0}, {"BELL_INSIDE_SHADE", 0.32}, {"WEAR", 0.30}, {"BELL_SUN", 0.35}};
    // The hatches, as vec4(x, z, half width, half length), and this design's paints.
    char hatches[256];
    std::snprintf(hatches, sizeof hatches, "vec4(%.3f, %.3f, %.3f, %.3f)", kHatches[0][0], kHatches[0][1], kHatches[0][2], kHatches[0][3]);
    s.vectors = {{"HATCH_A", hatches}};
    std::snprintf(hatches, sizeof hatches, "vec4(%.3f, %.3f, %.3f, %.3f)", kHatches[1][0], kHatches[1][1], kHatches[1][2], kHatches[1][3]);
    s.vectors.push_back({"HATCH_B", hatches});
    s.vectors.push_back({"kModernWhite", "vec3(0.78, 0.785, 0.79)"});
    s.vectors.push_back({"kUnderside", "vec3(0.105, 0.11, 0.12)"});
    s.plating = kPlating;
    return s;
}

}  // namespace wx::shipmesh
