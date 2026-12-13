// The classic design of the player's ship (render/ship_design.h), the first it had: a lifting body
// with a rounded nose, a glazed canopy, delta wings blended into the hull, an engine nacelle through
// each wing, two canted fins, two large engine bells aft, landing gear and boarding stairs on the
// right side; and its livery, white with an orange band, dark tiles low on the flanks.
#include <algorithm>

#include "render/ship_mesh.h"

namespace wx::shipmesh {

namespace {

constexpr const ShipMeasures& kShip = kClassicShip;
// The zone of this design's livery after the shared ones (render/ship_mesh.h).
constexpr float kNacelleZone = 3.0f;

double smoothMax(double a, double b, double k) {
    const double h = std::max(k - std::fabs(a - b), 0.0) / k;
    return std::max(a, b) + h * h * k * 0.25;
}
double smoothMin(double a, double b, double k) { return -smoothMax(-a, -b, k); }

// ---- The shape of the hull ----
//
// The hull is a lifting body: at every place along the ship its section is a lens, round above and
// flatter below, widest at the height of the "chine". The wings are part of the same skin: where there
// is a wing, the section goes on outwards as an aerofoil, joined to the body by a fillet.

constexpr double kBowZ = -23.4, kSternZ = 16.9;
// {z, height of the chine, half width, height above the chine, depth below it}
constexpr double kBody[][5] = {{-23.40, 0.95, 0.00, 0.00, 0.00}, {-23.35, 0.95, 0.21, 0.13, 0.10}, {-23.20, 0.95, 0.42, 0.26, 0.20}, {-22.80, 0.96, 0.72, 0.40, 0.33},
                               {-22.00, 0.97, 1.06, 0.58, 0.46}, {-20.50, 1.00, 1.52, 0.82, 0.60}, {-18.00, 1.07, 2.12, 1.17, 0.72}, {-14.50, 1.17, 2.78, 1.62, 0.79},
                               {-10.00, 1.26, 3.36, 2.00, 0.80}, {-5.00, 1.33, 3.86, 2.22, 0.80},  {1.00, 1.35, 4.24, 2.36, 0.82},   {8.00, 1.35, 4.52, 2.46, 0.88},
                               {13.00, 1.35, 4.58, 2.36, 0.98},  {16.40, 1.35, 4.40, 2.02, 1.06},  {16.90, 1.35, 4.14, 1.80, 0.94}};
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
    return {curves[0](z), curves[1](z), curves[2](z), curves[3](z)};
}
// How square the lens is above and below the chine: round at the nose, fuller further aft.
double roundnessAbove(double z) { return lerp(2.0, 2.6, smoothstep(-22.5, -15.0, z)); }
double roundnessBelow(double z) { return lerp(2.0, 3.2, smoothstep(-22.5, -14.0, z)); }

// The wings, seen from above: the leading edge runs from the root to the tip, the trailing edge back
// to the root a little further aft.
constexpr double kWingRootX = 4.3, kWingTipX = 9.5, kWingRootLeZ = 1.0, kWingTipLeZ = 8.6, kWingTipTeZ = 13.6, kWingRootTeZ = 15.4;
constexpr double kLeSlope = (kWingTipX - kWingRootX) / (kWingTipLeZ - kWingRootLeZ), kTeSlope = (kWingTipX - kWingRootX) / (kWingRootTeZ - kWingTipTeZ);
constexpr double kWingDrop = 0.10, kWingRise = 0.055;     // the wing's plane under the chine at the root, and its rise per metre outwards
double wingEdge(double z) {
    return smoothMin(smoothMin(kWingRootX + (z - kWingRootLeZ) * kLeSlope, kWingTipX, 0.25), kWingRootX + (kWingRootTeZ - z) * kTeSlope, 0.25);
}
// Half the width of the whole skin at z.
double outline(double z) { return smoothMax(bodyAt(z).half, wingEdge(z), 1.2); }
double leadingEdge(double ax) { return kWingRootLeZ + std::max(ax - kWingRootX, 0.0) / kLeSlope; }
double trailingEdge(double ax) { return kWingRootTeZ - std::max(ax - kWingRootX, 0.0) / kTeSlope; }
// Thickness of an aerofoil along its chord (0 at the leading edge .. 1 at the trailing edge), 1 at its thickest.
double aerofoil(double c) {
    if (c <= 0 || c >= 1) return 0;
    return 2.969 * std::sqrt(c) - 1.26 * c - 3.516 * c * c + 2.843 * c * c * c - 1.036 * c * c * c * c;
}
double wingPlane(const Section& s, double ax) { return s.chine - kWingDrop + kWingRise * std::max(ax - kWingRootX, 0.0); }
// The wing alone at (x, z): its upper and lower faces, pushed far apart the wrong way outside its plan.
void wingAt(const Section& s, double ax, double z, double& top, double& bottom) {
    const double le = leadingEdge(ax), te = trailingEdge(ax);
    const double outside = std::max(std::max(le - z, z - te), std::max(ax - kWingTipX, 0.0));
    double thick = 0;
    if (outside <= 0 && te - le > 1e-6) {
        thick = lerp(1.05, 0.30, saturate((ax - kWingRootX) / (kWingTipX - kWingRootX))) * aerofoil((z - le) / (te - le));
        thick *= std::sqrt(saturate((kWingTipX - ax) / 0.3));
    }
    const double plane = wingPlane(s, ax), away = 4.0 * std::max(outside, 0.0);
    top = plane + 0.62 * thick - away;
    bottom = plane - 0.38 * thick + away;
}
double hullTop(double x, double z) {
    const Section s = bodyAt(z);
    const double ax = std::fabs(x), n = roundnessAbove(z);
    const double body = ax < s.half ? s.chine + s.above * std::pow(1.0 - std::pow(ax / s.half, n), 1.0 / n) : s.chine - 0.35 * (ax - s.half);
    double top, bottom;
    wingAt(s, ax, z, top, bottom);
    return smoothMax(body, top, 0.7);
}
double hullBottom(double x, double z) {
    const Section s = bodyAt(z);
    const double ax = std::fabs(x), n = roundnessBelow(z);
    const double body = ax < s.half ? s.chine - s.below * std::pow(1.0 - std::pow(ax / s.half, n), 1.0 / n) : s.chine + 0.35 * (ax - s.half);
    double top, bottom;
    wingAt(s, ax, z, top, bottom);
    return smoothMin(body, bottom, 0.5);
}
// A frame lying on the hull's upper or lower skin: y points out of the hull, z aft along the skin.
Frame onHull(double x, double z, bool above) {
    const auto height = above ? hullTop : hullBottom;
    const double e = 0.04, dx = (height(x + e, z) - height(x - e, z)) / (2 * e), dz = (height(x, z + e) - height(x, z - e)) / (2 * e);
    Frame f;
    f.o = {x, height(x, z), z};
    f.ay = normalize(above ? dvec3(-dx, 1, -dz) : dvec3(dx, -1, dz));
    f.az = normalize(dvec3(0, dz, 1));
    f.ax = cross(f.ay, f.az);
    return f;
}
// Where the body's flank is at a given height above the chine (as a share of the body's height there).
double flankX(double z, double share) {
    const Section s = bodyAt(z);
    const double n = roundnessAbove(z);
    return s.half * std::pow(1.0 - std::pow(saturate(share), n), 1.0 / n);
}
// A frame on the body's flank: x points out of the hull, y up the skin, z aft.
Frame onFlank(double side, double z, double share) {
    const Section s = bodyAt(z);
    const double e = 0.01, x0 = flankX(z, share - e), x1 = flankX(z, share + e);
    Frame f;
    f.o = {side * flankX(z, share), s.chine + s.above * share, z};
    f.ay = normalize(dvec3(side * (x1 - x0), s.above * 2 * e, 0));
    f.az = {0, 0, 1};
    f.ax = normalize(dvec3(side * f.ay.y, -side * f.ay.x, 0));
    return f;
}

// ---- What stands on the hull ----

// The engines: {x, y, z of the mouth, radius of the mouth}. Two main ones aft, one in each wing's nacelle.
// The main bells are a little narrower than the stern is tall, so that the hull, not its engines, gives the ship its outline from behind.
constexpr double kEngines[4][4] = {{kShip.engines[0].x, kShip.engines[0].y, kShip.engines[0].z, kShip.engines[0].r},
                                   {kShip.engines[1].x, kShip.engines[1].y, kShip.engines[1].z, kShip.engines[1].r},
                                   {kShip.engines[2].x, kShip.engines[2].y, kShip.engines[2].z, kShip.engines[2].r},
                                   {kShip.engines[3].x, kShip.engines[3].y, kShip.engines[3].z, kShip.engines[3].r}};
static_assert(kShip.engineCount == 4, "two main engines and one in each nacelle");
constexpr double kNacelleX = kShip.engines[3].x, kNacelleY = kShip.engines[3].y, kNacelleZ0 = 2.3, kNacelleZ1 = 13.9, kNacelleR = 0.96;
// The canopy over the pilot (kCockpitEye in render/ship_design.h): a bubble of glass round the
// cockpit's room (render/cockpit_renderer.cpp), standing on a coaming that rises out of the hull
// ahead of it; a fairing runs aft from it down into the spine. Its windscreen lies back along the
// room's, a little outside it. Its sections, in metres from the eyes (z aft): {z, half width at the
// sill, height of the top, half width of the top, rounding}; the foot of the glass is just under the
// room's sill (canopy::sillAt), low at the windscreen.
constexpr double kCanopy[][5] = {{-2.85, 1.00, -0.86, 0.94, 0.0},  {-2.55, 1.07, -0.58, 0.84, 0.18}, {-2.10, 1.17, -0.12, 0.74, 0.30},
                                 {-1.60, 1.26, 0.40, 0.68, 0.36},  {-1.10, 1.33, 0.74, 0.68, 0.40},  {-0.40, 1.36, 0.80, 0.72, 0.42},
                                 {0.62, 1.36, 0.78, 0.72, 0.42}};
double glassFoot(double z) { return canopy::sillAt(z) - 0.02; }      // from the eyes, z from the eyes
constexpr double kCanopyZ0 = kCockpitEyeZ - 3.9, kCanopyZ1 = kCockpitEyeZ + 6.6;
// The fins: canted outwards, swept, on the hull's shoulders.
constexpr double kFinX = 3.0, kFinRootY = 2.7, kFinSpan = 4.6, kFinCant = 0.31, kFinRootZ = 8.2, kFinRootChord = 8.0, kFinSweep = 5.2, kFinTipChord = 3.2;
constexpr double kDishX = 0.0, kDishZ = 4.0;      // the vertical axis the sensor turns about
// The boarding stairs, on the right flank: a door's width along the ship, hinged at the sill, let down
// outwards at kStairAngle below the horizontal; folded, they turn kStairStow up into the hull and shorten.
constexpr double kDoorZ0 = -1.25, kDoorZ1 = -0.15, kDoorSill = 0.06, kDoorHead = 0.80, kStairAngle = 0.63, kStairStow = 2.88, kStairShort = 0.5;
static_assert(0.5 * (kDoorZ0 + kDoorZ1) == kShip.doorZ, "the door where the walker comes out");
Point stairHinge() {
    const double z = 0.5 * (kDoorZ0 + kDoorZ1);
    const Section s = bodyAt(z);
    return {flankX(z, kDoorSill), s.chine + s.above * kDoorSill};
}

void buildHull(MeshBuilder& m, bool fine) {
    const int n1 = fine ? 14 : 7, n2 = fine ? 12 : 6;       // steps across half the body, then across a wing
    std::vector<double> stations;
    const double nose[] = {0.0, 0.02, 0.05, 0.11, 0.2, 0.33, 0.52, 0.8, 1.15, 1.6, 2.2, 2.9};
    for (size_t i = 0; i < std::size(nose); i += fine ? 1 : 2) stations.push_back(kBowZ + nose[i]);
    for (double z = kBowZ + 3.6; z < kSternZ - 0.7; z += fine ? 0.55 : 1.6) stations.push_back(z);
    stations.push_back(kSternZ - 0.5);
    stations.push_back(kSternZ);
    const int across = n1 + n2, topCount = 2 * across + 1;
    std::vector<std::vector<dvec3>> rings;
    for (double z : stations) {
        const Section s = bodyAt(z);
        const double w = outline(z);
        auto lateral = [&](int i, double n) {
            const int k = std::abs(i);
            double x = 0;
            if (k <= n1) x = s.half * std::pow(std::sin(0.5 * kPi * k / n1), 2.0 / n);
            else x = s.half + (w - s.half) * (0.5 - 0.5 * std::cos(kPi * double(k - n1) / n2));
            return i < 0 ? -x : x;
        };
        std::vector<dvec3> ring;
        for (int i = -across; i <= across; ++i) {
            const double x = lateral(i, roundnessAbove(z));
            ring.push_back({x, hullTop(x, z), z});
        }
        for (int i = across - 1; i > -across; --i) {
            const double x = lateral(i, roundnessBelow(z));
            ring.push_back({x, std::min(hullBottom(x, z), hullTop(x, z)), z});
        }
        rings.push_back(std::move(ring));
    }
    m.extraAt = [](const dvec3& p) {
        const Section s = bodyAt(p.z);
        return Extra{s.half > 1e-6 ? float(p.x / s.half) : 0.0f, s.above > 1e-6 ? float((p.y - s.chine) / s.above) : 0.0f,
                     float(outline(p.z) - std::fabs(p.x)), kBodyZone};
    };
    for (size_t s = 0; s + 1 < rings.size(); ++s) {
        const size_t n = rings[s].size();
        for (size_t i = 0; i < n; ++i) {
            const dvec3 a = rings[s][i], b = rings[s][(i + 1) % n], c = rings[s + 1][(i + 1) % n], d = rings[s + 1][i];
            const bool above = int(i) < topCount - 1;
            m.face(a, d, c, above ? kPaint : kTile, above ? kHullPart : kTilePart);
            m.face(a, c, b, above ? kPaint : kTile, above ? kHullPart : kTilePart);
        }
    }
    // The stern is closed by a flat wall, from which the engines stand out.
    m.extraAt = nullptr;
    m.extra = {0, 0, 0, kPlainZone};
    const std::vector<dvec3>& last = rings.back();
    const dvec3 centre(0, bodyAt(kSternZ).chine + 0.3, kSternZ);
    for (size_t i = 0; i < last.size(); ++i) m.faceTowards(centre, last[i], last[(i + 1) % last.size()], kPaintDark, kHullPart, {0, 0, 1});
}

// An engine: a bell with its hoops, the glowing inside of the bell with a plug in its throat, and
// the struts that hold it.
void buildEngine(MeshBuilder& m, const double* en, bool fine) {
    Frame f;
    f.o = {en[0], en[1], 0};
    const double r = en[3], mouth = en[2];
    const int sides = fine ? 48 : 16;
    auto at = [&](double radii) { return mouth - radii * r; };
    const dvec3 axis = f.o;
    m.extraAt = [axis, mouth, r](const dvec3& p) {
        return Extra{float(std::atan2(p.y - axis.y, p.x - axis.x) / (2 * kPi) + 0.5), float(1.0 - (mouth - p.z) / (1.85 * r)), 0.0f, float(r)};
    };
    m.revolve(f, {{at(2.2), 0.62 * r}, {at(1.95), 0.56 * r}, {at(1.7), 0.60 * r}, {at(1.2), 0.74 * r}, {at(0.6), 0.90 * r}, {at(0.15), 0.985 * r}, {at(0.0), r}},
              kDarkSteel, kBellPart, sides);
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
    m.revolve(f, {{at(1.85), 0.25 * r}, {at(1.25), 0.20 * r}, {at(0.75), 0.07 * r}, {at(0.6), 0.0}}, kNozzle, kNozzlePart, fine ? 24 : 8);
    m.extraAt = nullptr;
    m.extra = {0, 0, 0, kPlainZone};
    m.revolve(f, {{at(0.0), r}, {at(-0.03), 0.978 * r}, {at(0.0), 0.955 * r}}, kSteel, kMetalPart, sides);
    if (!fine) return;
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
    const int round = fine ? 40 : 14;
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

    buildHull(m, fine);

    // The canopy's coaming and the fairing behind it: painted, part of the hull. The glass comes last
    // (see the end).
    {
        const double ey = kCockpitEyeY, ez = kCockpitEyeZ;
        auto span = [](double z, double top, double bottom, double halfTop, double halfBottom, double radius) {
            return trapeze(z, 0.5 * (top + bottom), halfTop, halfBottom, 0.5 * (top - bottom), radius);
        };
        std::vector<Ring> rings;
        // Out of the hull ahead of the windscreen, up to its sill, then under the glass. Ahead of the
        // sill its top stays under the line from the eyes over the sill, so that the pilot sees the
        // nose beyond it rather than its back.
        auto sill = [&](double z) { return ey + glassFoot(z - ez) + 0.02; };
        const double deep = ey - 1.05, front = ez + kCanopy[0][0];
        auto sight = [&](double z) { return ey + (sill(front) - ey) * (ez - z) / (ez - front) - 0.02; };
        const int ramp = fine ? 6 : 2;
        for (int k = 0; k < ramp; ++k) {
            const double t = double(k) / ramp, z = lerp(kCanopyZ0, front, t), rise = std::sin(0.5 * kPi * t);
            rings.push_back(span(z, std::max(hullTop(0, z) - 0.06, std::min(sight(z), lerp(hullTop(0, z) - 0.06, sill(front), rise))), deep, lerp(0.20, kCanopy[0][1], std::sqrt(rise)), lerp(0.40, 0.85 * kCanopy[0][1], rise), 0.08));
        }
        for (const auto& c : kCanopy) rings.push_back(span(ez + c[0], sill(ez + c[0]), deep, c[1], 0.85 * c[1], 0.08));
        m.extraAt = nullptr;
        m.extra = {0, 0, 0, kPlainZone};
        m.loft(rings, kPaint, Frame{}, kHullPart, true, true);
        // The fairing: from the back of the glass, the canopy's girth falls to the spine.
        rings.clear();
        const auto& last = kCanopy[std::size(kCanopy) - 1];
        const int steps = fine ? 16 : 5;
        for (int k = 0; k <= steps; ++k) {
            const double t = double(k) / steps, z = lerp(ez + last[0], kCanopyZ1, t), fall = smoothstep(0.0, 1.0, std::pow(t, 0.7));
            const double top = lerp(ey + last[2], hullTop(0.5, z) + 0.30, fall), halfTop = lerp(last[3], 0.30, fall), halfBottom = lerp(last[1], 0.56, fall);
            const double foot = glassFoot(last[0]), bottom = std::min(ey + foot, hullTop(halfBottom, z) - 0.2);
            rings.push_back(span(z, top, bottom, halfTop, halfBottom + 0.5 * (ey + foot - bottom) * (halfBottom - halfTop) / std::max(top - ey - foot, 0.3),
                                 lerp(last[4], 0.10, fall)));
        }
        m.loft(rings, kPaint, Frame{}, kHullPart, false, true);
        plain();
    }
    // A spine runs aft from the canopy, broken by the docking ring.
    auto spineTop = [](double z) { return hullTop(0.5, z) + 0.26; };
    auto spine = [&](double z0, double z1) {
        std::vector<Ring> rings;
        const int steps = fine ? std::max(4, int((z1 - z0) / 0.7)) : 3;
        for (int k = 0; k <= steps; ++k) {
            const double t = double(k) / steps, z = lerp(z0, z1, t);
            const double h = 0.03 + 0.30 * smoothstep(0.0, std::min(0.3, 1.2 / (z1 - z0)), t) * smoothstep(1.0, 1.0 - std::min(0.3, 1.6 / (z1 - z0)), t);
            rings.push_back(trapeze(z, hullTop(0.5, z) - 0.07 + 0.5 * h, 0.30, 0.56, 0.5 * h + 0.03, 0.10));
        }
        m.loft(rings, kPaint, Frame{}, kHullPart, true, true);
    };
    spine(kCanopyZ1 - 0.9, -6.3);
    spine(-2.7, 13.4);
    {
        // The docking ring, with its hatch and four latches.
        const Frame f{{0, hullTop(0.95, -4.5) - 0.05, -4.5}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
        m.revolve(f, {{0.0, 1.14}, {0.20, 1.07}, {0.27, 0.98}, {0.27, 0.80}, {0.15, 0.76}}, kSteel, kMetalPart, round);
        m.revolve(f, {{0.15, 0.76}, {0.15, 0.0}}, kPaintDark, kHullPart, round);
        if (fine)
            for (int k = 0; k < 4; ++k) {
                const double a = kPi / 4 + k * kPi / 2;
                const dvec3 at = f.at(0.89 * std::cos(a), 0.89 * std::sin(a), 0.29);
                m.box(at - dvec3(0.07, 0.03, 0.07), at + dvec3(0.07, 0.03, 0.07), 0.015, kDarkSteel, kMetalPart);
            }
    }

    // The fins.
    for (double side : {-1.0, 1.0}) {
        Frame f;
        f.o = {side * kFinX, kFinRootY, kFinRootZ};
        f.ax = {0, 0, 1};
        f.az = {side * std::sin(kFinCant), std::cos(kFinCant), 0};
        f.ay = cross(f.az, f.ax);
        std::vector<Ring> rings;
        const int steps = fine ? 10 : 3, along = fine ? 12 : 5;
        for (int k = 0; k <= steps; ++k) {
            const double q = double(k) / steps, chord = lerp(kFinRootChord, kFinTipChord, q), thick = lerp(0.36, 0.13, q) * (k == steps ? 0.45 : 1.0);
            Ring ring{(k == steps ? 1.012 : q) * kFinSpan, {}, 0.0};
            for (int i = 0; i <= along; ++i) {
                const double c = 0.5 - 0.5 * std::cos(kPi * i / along);
                ring.outline.push_back({kFinSweep * q + chord * c, 0.5 * thick * aerofoil(c)});
            }
            for (int i = along - 1; i >= 1; --i) {
                const double c = 0.5 - 0.5 * std::cos(kPi * i / along);
                ring.outline.push_back({kFinSweep * q + chord * c, -0.5 * thick * aerofoil(c)});
            }
            rings.push_back(std::move(ring));
        }
        m.extraAt = [f, side](const dvec3& p) {
            const double q = dot(p - f.o, f.az) / kFinSpan;
            return Extra{float((dot(p - f.o, f.ax) - kFinSweep * q) / lerp(kFinRootChord, kFinTipChord, saturate(q))), float(q), float(side), kFinZone};
        };
        m.loft(rings, kPaint, f, kHullPart, false, true);
        plain();
        // A white light at the top of each fin's trailing edge.
        const dvec3 tip = f.at(kFinSweep + kFinTipChord - 0.02, 0, kFinSpan - 0.25);
        light(tip - dvec3(0.035, 0.11, 0.05), tip + dvec3(0.035, 0.11, 0.09), kWhite, kSteadyLamp, 0.9);
    }

    // The nacelles: an intake with its spike, the body through the wing, louvres, and the engine behind.
    for (double side : {-1.0, 1.0}) {
        Frame f;
        f.o = {side * kNacelleX, kNacelleY, 0};
        const double R = kNacelleR, n0 = kNacelleZ0;
        m.extraAt = [side](const dvec3& p) {
            return Extra{float(std::atan2(p.y - kNacelleY, (p.x - side * kNacelleX) * side) / (2 * kPi) + 0.5), float((p.z - kNacelleZ0) / (kNacelleZ1 - kNacelleZ0)), float(side), kNacelleZone};
        };
        m.revolve(f, {{n0, 0.70 * R}, {n0 + 0.12, 0.82 * R}, {n0 + 0.6, 0.92 * R}, {n0 + 1.8, 0.985 * R}, {n0 + 3.2, R}, {10.4, R}, {12.2, 0.94 * R}, {13.6, 0.81 * R}, {13.9, 0.70 * R}, {13.9, 0.45 * R}},
                  kPaint, kHullPart, round);
        plain();
        m.revolve(f, {{n0 + 0.07, 0.585 * R}, {n0 - 0.03, 0.62 * R}, {n0 - 0.05, 0.66 * R}, {n0, 0.70 * R}}, kSteel, kMetalPart, round);
        m.revolve(f, {{n0 + 2.2, 0.0}, {n0 + 2.2, 0.47 * R}, {n0 + 0.07, 0.585 * R}}, kDarkSteel, kDarkPart, round);
        m.revolve(f, {{n0 - 0.5, 0.0}, {n0 - 0.38, 0.07 * R}, {n0 + 0.3, 0.25 * R}, {n0 + 2.2, 0.38 * R}}, kSteel, kMetalPart, fine ? 24 : 8);
        if (fine)
            for (int k = 0; k < 7; ++k) {
                const double a = 0.95, z = 10.3 + 0.30 * k;
                const dvec3 out(side * std::cos(a), std::sin(a), 0);
                m.box(Frame{f.o + out * (R + 0.005) + dvec3(0, 0, z), {0, 0, 1}, out, {-side * std::sin(a), std::cos(a), 0}}, {0.10, 0.022, 0.34}, 0.01, kDarkSteel, kDarkPart);
            }
    }
    for (const auto& en : kEngines) buildEngine(m, en, fine);
    plain();
    // Round the main engines, a collar where each leaves the stern; between them, a tail cone with a white light.
    for (int e = 0; e < 2; ++e) {
        const Frame f{{kEngines[e][0], kEngines[e][1], 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        const double r = kEngines[e][3];
        m.revolve(f, {{kSternZ - 0.5, 1.02 * r}, {kSternZ + 0.15, 0.99 * r}, {kSternZ + 0.42, 0.86 * r}, {kSternZ + 0.42, 0.64 * r}}, kPaintDark, kHullPart, round);
    }
    {
        const Frame f{{0, kEngines[0][1], 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        m.revolve(f, {{kSternZ - 0.3, 0.66}, {kSternZ + 0.6, 0.52}, {kSternZ + 1.45, 0.22}, {kSternZ + 1.62, 0.09}}, kPaintDark, kHullPart, fine ? 24 : 8);
        m.extra = {kSteadyLamp, 0, 0, 0};
        m.revolve(f, {{kSternZ + 1.62, 0.09}, {kSternZ + 1.70, 0.07}, {kSternZ + 1.74, 0.0}}, kWhite, kLightPart, fine ? 24 : 8);
        lamp({0, kEngines[0][1], kSternZ + 1.74}, kWhite, kSteadyLamp, 0.8);
        plain();
    }

    // Wing tips: a rail that carries the position light forward (red to port, green to starboard) and a strobe aft.
    for (double side : {-1.0, 1.0}) {
        const double y = wingPlane(bodyAt(12.0), kWingTipX) + 0.02;
        const Frame f{{side * (kWingTipX + 0.02), y, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        m.revolve(f, {{kWingTipLeZ + 0.52, 0.135}, {kWingTipLeZ + 1.1, 0.16}, {13.1, 0.16}, {13.62, 0.10}}, kPaint, kHullPart, fine ? 16 : 6);
        m.extra = {kSteadyLamp, 0, 0, 0};
        m.revolve(f, {{kWingTipLeZ + 0.22, 0.0}, {kWingTipLeZ + 0.27, 0.07}, {kWingTipLeZ + 0.38, 0.115}, {kWingTipLeZ + 0.52, 0.135}}, side < 0 ? kRed : kGreen, kLightPart, fine ? 16 : 6);
        lamp({side * (kWingTipX + 0.1), y, kWingTipLeZ + 0.3}, side < 0 ? kRed : kGreen, kSteadyLamp, 0.9);
        m.extra = {kStrobeLamp, 0, 0, 0};
        m.revolve(f, {{13.62, 0.10}, {13.80, 0.07}, {13.88, 0.0}}, kWhite, kLightPart, fine ? 16 : 6);
        lamp({side * (kWingTipX + 0.1), y, 13.85}, kWhite, kStrobeLamp, 2.2);
        plain();
        // Under the wing, the fairings of the tracks its flaps run on.
        for (double x : {7.0, 8.6}) {
            if (!fine) break;
            std::vector<Ring> rings;
            const double shape[][3] = {{11.7, 0.03, 0.02}, {12.3, 0.11, 0.10}, {13.5, 0.13, 0.13}, {14.3, 0.09, 0.08}, {14.75, 0.02, 0.02}};
            for (const auto& s : shape) {
                const double z = std::min(s[0], trailingEdge(x) + 0.35);
                rings.push_back(rectangle(z, side * x, hullBottom(x, std::min(z, trailingEdge(x) - 0.05)) - 0.6 * s[2], s[1], s[2], 0.8 * s[1]));
            }
            m.loft(rings, kTile, Frame{}, kTilePart, true, true);
        }
        // Landing lights under the wing roots.
        const dvec3 under(side * 3.3, hullBottom(3.3, 3.4) - 0.03, 3.4);
        light(under - dvec3(0.16, 0.03, 0.10), under + dvec3(0.16, 0.03, 0.10), kWhite, kLandingLamp, 1.8);
    }

    if (fine) {
        // Thrusters at the bow and at the stern, and two probes at the nose.
        for (double side : {-1.0, 1.0}) {
            buildThrusters(m, onFlank(side, -20.4, 0.50));
            buildThrusters(m, onFlank(side, 14.9, 0.42));
            const dvec3 root = onFlank(side, -21.6, 0.22).o;
            m.rod(root - dvec3(side * 0.05, 0, 0), root + dvec3(side * 0.13, -0.02, -0.16), 0.022, kSteel, kMetalPart, 8);
            m.rod(root + dvec3(side * 0.13, -0.02, -0.16), root + dvec3(side * 0.13, -0.02, -0.95), 0.016, kSteel, kMetalPart, 8);
        }
        const Frame bow = onHull(0, -21.4, true);
        buildThrusters(m, Frame{bow.o, bow.ay, bow.az, bow.ax});
        // Louvres over the machinery between the fins.
        for (int k = 0; k < 14; ++k)
            for (double side : {-1.0, 1.0}) {
                const Frame h = onHull(side * 1.45, 10.7 + 0.34 * k, true);
                m.box(Frame{h.o + h.ay * 0.025, h.ax, h.ay, h.az}, {0.62, 0.03, 0.10}, 0.012, kDarkSteel, kDarkPart);
            }
        // Aerials: two blades on the spine, one under the bow, and a whip.
        for (double z : {0.6, 8.9}) {
            const Frame f{{0, spineTop(z) - 0.04, z}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}};
            m.loft({rectangle(0.0, 0, 0, 0.024, 0.26, 0.02), rectangle(0.52, 0, 0.22, 0.012, 0.10, 0.01)}, kPaint, f, kHullPart, false, true);
        }
        {
            const Frame f{{0, hullBottom(0, -8.0) + 0.02, -8.0}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
            m.loft({rectangle(0.0, 0, 0, 0.024, 0.24, 0.02), rectangle(0.42, 0, 0.18, 0.012, 0.09, 0.01)}, kTile, f, kTilePart, false, true);
        }
        m.rod({0.22, spineTop(6.6) - 0.1, 6.6}, {0.22, spineTop(6.6) + 1.55, 7.0}, 0.013, kSteel, kMetalPart, 6);
    }
    {
        // The sensor: a bar that turns on a short mast (the shader turns it).
        const double y = spineTop(kDishZ) - 0.03;
        const Frame f{{kDishX, y, kDishZ}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
        m.revolve(f, {{0.0, 0.17}, {0.05, 0.17}, {0.09, 0.075}, {0.36, 0.065}, {0.40, 0.12}, {0.45, 0.12}, {0.45, 0.0}}, kSteel, kMetalPart, fine ? 20 : 8);
        m.box({kDishX - 0.82, y + 0.46, kDishZ - 0.075}, {kDishX + 0.82, y + 0.74, kDishZ + 0.075}, 0.035, kPaint, kDishPart);
        m.box({kDishX - 0.30, y + 0.50, kDishZ + 0.07}, {kDishX + 0.30, y + 0.70, kDishZ + 0.16}, 0.02, kPaintDark, kDishPart);
    }
    {
        // Red beacons above and below, which flash in turn.
        const Frame up{{0, spineTop(-1.5) - 0.03, -1.5}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
        m.extra = {kBeaconLamp, 0.0f, 0, 0};
        m.revolve(up, {{0.0, 0.11}, {0.07, 0.10}, {0.13, 0.06}, {0.15, 0.0}}, kRed, kLightPart, 14);
        lamp(up.at(0, 0, 0.12), kRed, kBeaconLamp, 2.4, 0.0);
        const Frame down{{0, hullBottom(0, 5.0) + 0.01, 5.0}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
        m.extra = {kBeaconLamp, 0.5f, 0, 0};
        m.revolve(down, {{0.0, 0.11}, {0.07, 0.10}, {0.13, 0.06}, {0.15, 0.0}}, kRed, kLightPart, 14);
        lamp(down.at(0, 0, 0.12), kRed, kBeaconLamp, 2.4, 0.5);
        plain();
    }

    // Landing gear: one leg under the bow, one under each nacelle.
    const dvec3 noseLeg(0, hullBottom(0, kClassicFeet[0].z) + 0.10, kClassicFeet[0].z);
    buildLeg(m, noseLeg, -1.0, fine);
    for (double side : {-1.0, 1.0}) buildLeg(m, {side * kNacelleX, kNacelleY - kNacelleR + 0.14, kClassicFeet[2].z}, 1.0, fine);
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
        m.box(Frame{top + dir * (0.5 * length) - normal * 0.105, {0, 0, 1}, normal, dir}, {half, 0.012, 0.5 * length}, 0.0, kPaint, kRampPart);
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
        m.extraAt = nullptr;
        m.extra = {0, 0, 0, kPlainZone};
        const int corners = m.corners;
        m.corners = fine ? 8 : 3;
        m.loft(rings, kGlass, Frame{}, kGlassPart, true, false);
        m.corners = corners;
    }

    m.smooth();
    return std::move(m.verts);
}

// The livery, painted by zone (see ShipModel::plating): the body and the wings white, a band of
// colour along the flanks over the dark tiles, a row of windows; the fins and the nacelles.
const char* kPlating = R"(
        if (zone < 0.5) {
            float a = vExtra.x, b = vExtra.y, ax = abs(P.x);
            float onWing = above(1.0, abs(a));
            if (abs(a) < 1.0) {
                // Round the body the courses follow its girth, and draw together towards the nose.
                float girth = atan(pow(max(abs(a), 1e-4), 1.3), pow(max(b, 1e-4), 1.3)) * sign(a);
                joint = plates(vec2(P.z, girth * 4.2), vec2(3.1, 1.24));
            } else {
                // On a wing they run along the span, their ends parallel to the leading edge.
                joint = plates(vec2(P.z - ax / LE_SLOPE, ax), vec2(3.0, 1.3));
            }
            float le = P.z - (WING_ROOT_LE_Z + max(ax - WING_ROOT_X, 0.0) / LE_SLOPE);     // metres behind the leading edge
            float te = WING_ROOT_TE_Z - max(ax - WING_ROOT_X, 0.0) / TE_SLOPE - P.z;        // metres ahead of the trailing edge
            // The dark tiles come up the flanks, higher at the bow; over them runs a band of colour, cut
            // on the slant at both ends.
            float tileLine = mix(0.30, 0.10, smoothstep(-16.0, 2.0, P.z));
            float low = (1.0 - onWing) * (1.0 - above(tileLine, b));
            float flank = (1.0 - onWing) * above(-21.9 + (tileLine + 0.12 - b) * 9.0, P.z) * (1.0 - above(11.6 + (b - tileLine) * 12.0, P.z));
            paint = mix(paint, kAccentPaint, flank * between(tileLine + 0.035, tileLine + 0.125, b));
            if (low > 0.0) {
                vec2 q = vec2(P.z, atan(pow(max(abs(a), 1e-4), 1.3), pow(max(b, 1e-4), 1.3)) * 4.2) / 0.34;
                q.x += 0.5 * mod(floor(q.y), 2.0);
                vec2 f = abs(fract(q) - 0.5);
                vec3 tile = vec3(0.040, 0.042, 0.047) * (0.8 + 0.5 * hash21(floor(q))) * (1.0 - 0.5 * stroke((0.5 - max(f.x, f.y)) * 0.34, 0.004) * near);
                paint = mix(paint, tile, low);
                sheen = mix(sheen, 0.62, low);
                joint.x = mix(joint.x, 1.0, low);
            }
            // The nose cone, and a matt black panel ahead of the canopy against the glare.
            float cone = 1.0 - above(-22.35, P.z);
            float glare = (1.0 - above(0.46, abs(a))) * above(0.45, b) * above(-22.35, P.z) * (1.0 - above(CANOPY_Z0 + 1.0, P.z));
            paint = mix(paint, kGraphite, max(cone, glare));
            sheen = mix(sheen, 0.85, glare);
            // Wings: dark leading edges, coloured tips over a thin line.
            float edgeBand = onWing * (1.0 - above(0.40, le));
            paint = mix(paint, kGraphite * 1.6, edgeBand);
            sheen = mix(sheen, 0.5, edgeBand);
            paint = mix(paint, kGraphite, onWing * between(8.36, 8.46, ax));
            paint = mix(paint, kAccentPaint, onWing * above(8.56, ax));
            // The moving surfaces at the trailing edge, in two parts on each wing.
            float span = between(6.7, 9.3, ax);
            lines = max(lines, span * stroke(te - 1.45, 0.012));
            lines = max(lines, step(te, 1.45) * max(stroke(ax - 6.7, 0.012), max(stroke(ax - 8.0, 0.012), stroke(ax - 9.3, 0.012))));
            // Two long hatches on the back, ahead of the docking ring's place and behind it.
            if (b > 0.5) {
                lines = max(lines, stroke(roundBox(vec2(ax - 1.55, P.z + 8.3), vec2(0.72, 1.55), 0.12), 0.011));
                lines = max(lines, stroke(roundBox(vec2(ax - 1.75, P.z - 6.6), vec2(0.80, 2.3), 0.12), 0.011));
            }
            if (abs(a) < 1.0) {
                // A row of windows over the band, and on the right the door.
                float cell = (P.z + 11.0) / 1.25, id = floor(cell);
                float row = step(-9.75, P.z) * step(P.z, -4.75);
                bool atDoor = a > 0.0 && P.z > DOOR_Z0 - 1.0 && P.z < DOOR_Z1 + 1.0;
                float hole = roundBox(vec2((fract(cell) - 0.5) * 1.25, (b - 0.69) * BODY_ABOVE), vec2(0.20, 0.13), 0.08);
                if (!atDoor) {
                    pane = row * (1.0 - above(0.0, hole));
                    lines = max(lines, row * stroke(hole - 0.03, 0.012));
                    lit = step(0.38, hash21(vec2(id, sign(a) + 2.0))) * (0.5 + 0.5 * hash21(vec2(id + 9.0, sign(a))));
                }
                if (a > 0.0) {
                    float door = roundBox(vec2(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1), (b - 0.5 * (DOOR_SILL + DOOR_HEAD)) * BODY_ABOVE),
                                          vec2(0.5 * (DOOR_Z1 - DOOR_Z0), 0.5 * (DOOR_HEAD - DOOR_SILL) * BODY_ABOVE), 0.14);
                    lines = max(lines, stroke(door, 0.014));
                    doorway = (1.0 - above(0.0, door)) * smoothstep(0.03, 0.15, uRamp);
                    // A small window in the door, and a red handle line under it.
                    float port = roundBox(vec2(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1), (b - 0.60) * BODY_ABOVE), vec2(0.17, 0.12), 0.07);
                    pane = max(pane, 1.0 - above(0.0, port));
                    paint = mix(paint, vec3(0.55, 0.03, 0.02), (1.0 - above(0.0, door)) * between(0.40, 0.42, b) * step(abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1)), 0.22));
                }
                // The number, small, on both sides of the bow under the band.
                vec2 uv = vec2((a > 0.0 ? -11.0 - P.z : P.z + 13.2) / 2.2, (P.y - (BOW_NUMBER_Y)) / 0.55);
                paint = mix(paint, kGraphite, number(uv));
            }
        } else if (zone < 1.5) {
            vec2 q = abs(nModel.y) > 0.6 ? P.zx : (abs(nModel.x) > 0.6 ? P.zy : P.xy);
            joint = plates(q, vec2(1.9, 0.9));
            paint *= vCol;
        } else if (zone < 2.5) {
            // A fin: its tip in colour over a thin line, a dark leading edge, the rudder, and the number.
            float c = vExtra.x, q = vExtra.y;
            joint = plates(P.zy, vec2(2.0, 1.02));
            paint = mix(paint, kGraphite, between(0.795, 0.815, q));
            paint = mix(paint, kAccentPaint, above(0.84, q));
            paint = mix(paint, kGraphite * 1.6, 1.0 - above(0.035, c));
            lines = max(lines, stroke((c - 0.74) * 5.0, 0.012) * between(0.07, 0.97, q));
            lines = max(lines, stroke((q - 0.07) * FIN_SPAN, 0.012) * step(0.74, c));
            vec2 uv = vec2((nModel.x > 0.0 ? 14.65 - P.z : P.z - 11.25) / 3.4, (P.y - FIN_NUMBER_Y) / 0.85);
            paint = mix(paint, kGraphite, number(uv));
        } else {
            // A nacelle: a dark lip, a ring of colour behind it.
            float along = vExtra.y;
            joint = plates(vec2(P.z, vExtra.x * 6.6), vec2(1.9, 0.83));
            paint = mix(paint, kAccentPaint, between(0.085, 0.125, along));
            paint = mix(paint, kGraphite, 1.0 - above(0.03, along));
            paint = mix(paint, kGraphite * 1.5, above(0.93, along));
        }
)";

}  // namespace

ShipModel buildClassicShip() {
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
    const double doorZ = 0.5 * (kDoorZ0 + kDoorZ1);
    const Section bow = bodyAt(-12.1);
    s.livery = {{"WING_ROOT_X", kWingRootX}, {"WING_ROOT_LE_Z", kWingRootLeZ}, {"WING_ROOT_TE_Z", kWingRootTeZ}, {"LE_SLOPE", kLeSlope},
                {"TE_SLOPE", kTeSlope}, {"CANOPY_Z0", kCanopyZ0}, {"DOOR_Z0", kDoorZ0}, {"DOOR_Z1", kDoorZ1},
                {"DOOR_SILL", kDoorSill}, {"DOOR_HEAD", kDoorHead}, {"BODY_ABOVE", bodyAt(doorZ).above}, {"BOW_NUMBER_Y", bow.chine + 0.45 * bow.above},
                {"FIN_SPAN", kFinSpan}, {"FIN_NUMBER_Y", kFinRootY + 1.45},
                // The canopy's frames white, plates in plain courses, the engines' insides bright.
                {"GLASS_FRAME_DARK", 0.0}, {"GROOVE_DEPTH", 0.55}, {"ODD_PANELS", 0.0}, {"BELL_INSIDE_SHADE", 1.0}, {"WEAR", 1.0}, {"BELL_SUN", 1.0}};
    s.plating = kPlating;
    return s;
}

}  // namespace wx::shipmesh
