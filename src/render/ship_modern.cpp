// The modern design of the player's ship (render/ship_design.h): a faceted hull with a wedge nose
// and a strake along its chines, a glazed canopy, swept wings with turned-down winglets, two armoured
// engine housings aft with their intakes, stabilisers and petalled nozzles, a smaller engine in the
// tail between them, landing gear and boarding stairs on the right side; and its livery, white over
// gunmetal with orange lines.
#include <algorithm>

#include "render/ship_mesh.h"

namespace wx::shipmesh {

namespace {

constexpr const ShipMeasures& kShip = kModernShip;
// The zones of this design's livery, after the shared ones (render/ship_mesh.h).
constexpr float kHousingZone = 3.0f, kWingZone = 4.0f, kArmourZone = 5.0f;

// ---- The shape of the hull ----
//
// The hull is faceted: at every place along the ship its section is a flattened hexagon with a
// bevel on every crease. A flat deck along the back, a shoulder sloping down from it, a steep upper
// flank down to the chine, where the hull is widest, then a lower flank sloping in to a flat belly.
// Along the chine runs a thin blade, the strake, that widens from the nose aft and runs into the
// wings' leading edge. The wings, the engines' housings and the fins are bodies of their own.

constexpr double kBowZ = -23.4, kSternZ = 17.2;
// {z, height of the chine, half width at the chine, height of the deck above it, depth of the belly below it}
constexpr double kBody[][5] = {{-23.40, 0.86, 0.00, 0.00, 0.00}, {-23.20, 0.86, 0.17, 0.08, 0.06}, {-22.70, 0.87, 0.47, 0.24, 0.16}, {-21.80, 0.89, 0.86, 0.46, 0.30},
                               {-20.20, 0.93, 1.40, 0.80, 0.46}, {-18.00, 1.00, 1.90, 1.17, 0.60}, {-15.00, 1.10, 2.33, 1.56, 0.72}, {-11.00, 1.20, 2.70, 1.90, 0.80},
                               {-6.00, 1.28, 2.94, 2.12, 0.84},  {0.00, 1.33, 3.00, 2.24, 0.86},   {6.00, 1.35, 2.86, 2.24, 0.88},   {11.00, 1.35, 2.42, 2.08, 0.90},
                               {15.00, 1.35, 1.86, 1.80, 0.88},  {17.20, 1.35, 1.46, 1.50, 0.74}};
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
// How far the strake stands out of the chine at z.
double strakeAt(double z) {
    static const Curve curve({{-22.6, 0.0}, {-20.0, 0.16}, {-15.0, 0.32}, {-9.0, 0.48}, {-4.0, 0.62}, {-1.5, 0.55}, {1.0, 0.22}, {3.0, 0.0}});
    return curve(z);
}
// The creases of the right half of the section at z, from the middle of the deck round to the middle
// of the belly: {x, y, radius of its bevel}.
using Crease = std::array<double, 3>;
constexpr int kCreases = 10, kStrakeTop = 4;      // creases 0 to kStrakeTop are the painted upper skin
std::array<Crease, kCreases> sectionAt(double z) {
    const Section s = bodyAt(z);
    const double w = s.half, a = s.above, b = s.below, c = s.chine, e = w + strakeAt(z), k = std::min(1.0, w / 1.5);
    return {{{0.0, c + a, 0.0}, {0.30 * w, c + 0.965 * a, 0.10 * k}, {0.74 * w, c + 0.62 * a, 0.16 * k}, {w, c + 0.05 * k, 0.05 * k}, {e, c + 0.018, 0.012},
             {e, c - 0.018, 0.012}, {w, c - 0.05 * k, 0.05 * k}, {0.80 * w, c - 0.60 * b, 0.12 * k}, {0.40 * w, c - b, 0.14 * k}, {0.0, c - b, 0.0}}};
}
// The skin's height at x along creases `from` to `to` (taken in the order of growing x).
double alongCreases(const std::array<Crease, kCreases>& s, double ax, const std::array<int, 5>& order, double beyond) {
    for (size_t i = 0; i + 1 < order.size(); ++i) {
        const Crease &p = s[size_t(order[i])], &q = s[size_t(order[i + 1])];
        if (ax <= q[0]) return q[0] - p[0] < 1e-9 ? std::max(p[1], q[1]) : lerp(p[1], q[1], (ax - p[0]) / (q[0] - p[0]));
    }
    const Crease& last = s[size_t(order.back())];
    return last[1] + beyond * (ax - last[0]);
}
double hullTop(double x, double z) { return alongCreases(sectionAt(z), std::fabs(x), {0, 1, 2, 3, 4}, -0.35); }
double hullBottom(double x, double z) { return alongCreases(sectionAt(z), std::fabs(x), {9, 8, 7, 6, 5}, 0.35); }
// A frame lying on the hull's upper or lower skin: y points out of the hull, z aft along the skin.
Frame onHull(double x, double z, bool above) {
    const auto height = above ? hullTop : hullBottom;
    const double e = 0.02, dx = (height(x + e, z) - height(x - e, z)) / (2 * e), dz = (height(x, z + e) - height(x, z - e)) / (2 * e);
    Frame f;
    f.o = {x, height(x, z), z};
    f.ay = normalize(above ? dvec3(-dx, 1, -dz) : dvec3(dx, -1, dz));
    f.az = normalize(dvec3(0, dz, 1));
    f.ax = cross(f.ay, f.az);
    return f;
}
// Where the upper flank and the shoulder are at a given height above the chine (as a share of the
// deck's height there).
double flankX(double z, double share) {
    const auto s = sectionAt(z);
    const double y = s[0][1] - bodyAt(z).above * (1.0 - share);
    for (int i = 3; i >= 1; --i) {
        const Crease &p = s[size_t(i)], &q = s[size_t(i - 1)];
        if (y <= q[1]) return y <= p[1] ? p[0] : lerp(p[0], q[0], (y - p[1]) / (q[1] - p[1]));
    }
    return 0.0;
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

// The wings, seen from above: the leading edge runs from the root, inside the hull, to the tip; the
// trailing edge comes back to the root, swept a little forwards. Their section is faceted like the
// hull's (kBlade), and they droop a little towards the tips.
constexpr double kWingRootX = 2.6, kWingTipX = 8.9, kWingRootLeZ = -3.0, kWingTipLeZ = 10.0, kWingTipTeZ = 13.6, kWingRootTeZ = 16.2;
constexpr double kLeSlope = (kWingTipX - kWingRootX) / (kWingTipLeZ - kWingRootLeZ), kTeSlope = (kWingTipX - kWingRootX) / (kWingRootTeZ - kWingTipTeZ);
constexpr double kWingRootY = 1.30, kWingDroop = 0.035;       // the wing's plane at the root, and its fall per metre outwards
double leadingEdge(double ax) { return kWingRootLeZ + (ax - kWingRootX) / kLeSlope; }
double trailingEdge(double ax) { return kWingRootTeZ - (ax - kWingRootX) / kTeSlope; }
double wingPlane(double ax) { return kWingRootY - kWingDroop * (ax - kWingRootX); }
double wingThickness(double ax) { return lerp(0.62, 0.16, saturate((ax - kWingRootX) / (kWingTipX - kWingRootX))); }
// The section of a wing or a fin: {share of the chord from the leading edge, height in thicknesses},
// round from the leading edge over the top and back under.
constexpr double kBlade[][2] = {{0.0, 0.0}, {0.36, 0.60}, {0.88, 0.22}, {1.0, 0.08}, {1.0, -0.08}, {0.88, -0.16}, {0.36, -0.40}};
double bladeHeight(double u, bool upper) {
    // The upper face runs through points 0, 1, 2, 3; the lower one through 0, 6, 5, 4.
    const int top[4] = {0, 1, 2, 3}, bottom[4] = {0, 6, 5, 4};
    const int* chain = upper ? top : bottom;
    u = saturate(u);
    for (int i = 0; i < 3; ++i) {
        const double* p = kBlade[chain[i]];
        const double* q = kBlade[chain[i + 1]];
        if (u <= q[0]) return lerp(p[1], q[1], (u - p[0]) / std::max(q[0] - p[0], 1e-9));
    }
    return kBlade[chain[3]][1];
}
// The wing's upper or lower skin at (x, z).
double wingSkin(double x, double z, bool upper) {
    const double ax = std::fabs(x), le = leadingEdge(ax), te = trailingEdge(ax);
    return wingPlane(ax) + wingThickness(ax) * bladeHeight((z - le) / (te - le), upper);
}

// The engines' housings: long armoured bodies either side of the aft hull, of octagonal section,
// around the main engines (kModernShip in render/ship_design.h). {z, half width, half height, chamfer}.
constexpr double kHousingX = kShip.engines[1].x, kHousingY = kShip.engines[1].y;
// Aft, the housing runs on round the nozzle, which stands back in it.
constexpr double kHousing[][4] = {{1.00, 0.42, 0.38, 0.15}, {1.35, 0.88, 0.83, 0.31}, {1.90, 1.22, 1.16, 0.43}, {2.80, 1.45, 1.40, 0.50},
                                  {4.00, 1.50, 1.45, 0.52}, {16.60, 1.50, 1.45, 0.52}, {17.90, 1.47, 1.42, 0.52}, {18.55, 1.43, 1.38, 0.50}};
constexpr double kHousingZ0 = 1.00, kHousingZ1 = 18.55, kHousingTop = kHousingY + 1.45, kHousingBottom = kHousingY - 1.45;
constexpr double kShroudR = 1.17;      // the round opening in the housing's end, where the nozzle is

// ---- What stands on the hull ----

// The engines: {x, y, z of the mouth, radius of the mouth}. Two main ones in the housings, a smaller
// one in the tail between them.
constexpr double kEngines[3][4] = {{kShip.engines[0].x, kShip.engines[0].y, kShip.engines[0].z, kShip.engines[0].r},
                                   {kShip.engines[1].x, kShip.engines[1].y, kShip.engines[1].z, kShip.engines[1].r},
                                   {kShip.engines[2].x, kShip.engines[2].y, kShip.engines[2].z, kShip.engines[2].r}};
static_assert(kShip.engineCount == 3 && kShip.engines[2].x == 0.0, "two main engines and the tail engine between them");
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
// The stabilisers: low, swept, canted outwards from the housings' upper outer corners.
constexpr double kFinX = 3.78, kFinRootY = 2.60, kFinSpan = 2.4, kFinCant = 0.80, kFinRootZ = 11.0, kFinRootChord = 5.4, kFinSweep = 3.3, kFinTipChord = 1.6;
// The winglets: blades that turn down and out from the wing tips.
constexpr double kWingletSpan = 1.25, kWingletCant = 0.60;
constexpr double kDishX = 0.0, kDishZ = 4.0;      // the vertical axis the sensor turns about
// The boarding stairs, on the right flank: a door's width along the ship, the door itself above the
// chine; the stairs are hinged at the strake's edge, which makes the step up to the door, and let down
// outwards at kStairAngle below the horizontal; folded, they turn kStairStow up into the hull and shorten.
constexpr double kDoorZ0 = -11.55, kDoorZ1 = -10.45, kDoorSill = 0.06, kDoorHead = 0.80, kStairAngle = 0.63, kStairStow = 2.88, kStairShort = 0.5;
static_assert(0.5 * (kDoorZ0 + kDoorZ1) == kShip.doorZ, "the door where the walker comes out");
Point stairHinge() {
    const double z = 0.5 * (kDoorZ0 + kDoorZ1);
    return {bodyAt(z).half + strakeAt(z) - 0.02, bodyAt(z).chine + 0.02};
}

// The outline of a chain of creases with their bevels, each rounded by `segments` + 1 points.
std::vector<Point> bevelled(const std::array<Crease, kCreases>& creases, int segments, std::vector<int>* owner) {
    std::vector<Point> out;
    for (int i = 0; i < kCreases; ++i) {
        const Crease& p = creases[size_t(i)];
        if (i == 0 || i == kCreases - 1) {
            out.push_back({p[0], p[1]});
            if (owner) owner->push_back(i);
            continue;
        }
        const Crease &a = creases[size_t(i - 1)], &b = creases[size_t(i + 1)];
        double d1x = p[0] - a[0], d1y = p[1] - a[1], d2x = b[0] - p[0], d2y = b[1] - p[1];
        const double l1 = std::hypot(d1x, d1y), l2 = std::hypot(d2x, d2y);
        const double t = std::min(p[2], 0.45 * std::min(l1, l2));
        if (l1 > 1e-9) { d1x /= l1; d1y /= l1; }
        if (l2 > 1e-9) { d2x /= l2; d2y /= l2; }
        const Point from{p[0] - d1x * t, p[1] - d1y * t}, to{p[0] + d2x * t, p[1] + d2y * t};
        for (int k = 0; k <= segments; ++k) {
            const double s = segments ? double(k) / segments : 0.5;
            out.push_back({(1 - s) * (1 - s) * from[0] + 2 * s * (1 - s) * p[0] + s * s * to[0], (1 - s) * (1 - s) * from[1] + 2 * s * (1 - s) * p[1] + s * s * to[1]});
            if (owner) owner->push_back(i);
        }
    }
    return out;
}

void buildHull(MeshBuilder& m, bool fine) {
    std::vector<double> stations;
    const double nose[] = {0.0, 0.04, 0.10, 0.20, 0.35, 0.55, 0.80, 1.10, 1.50, 2.00, 2.60, 3.30};
    for (size_t i = 0; i < std::size(nose); i += fine ? 1 : 2) stations.push_back(kBowZ + nose[i]);
    for (double z = kBowZ + 3.9; z < kSternZ - 0.4; z += fine ? 0.40 : 1.6) stations.push_back(z);
    stations.push_back(kSternZ - 0.15);
    stations.push_back(kSternZ);
    const int segments = fine ? 3 : 1;
    std::vector<std::vector<dvec3>> rings;
    std::vector<int> owner;           // which crease each point of a ring comes from
    for (double z : stations) {
        std::vector<int> own;
        const std::vector<Point> half = bevelled(sectionAt(z), segments, &own);
        std::vector<dvec3> ring;
        // The right half from the deck down to the keel, then the left half back up.
        for (const Point& p : half) ring.push_back({p[0], p[1], z});
        for (size_t i = half.size() - 2; i >= 1; --i) {
            ring.push_back({-half[i][0], half[i][1], z});
            own.push_back(own[i]);
        }
        if (owner.empty()) owner = own;
        rings.push_back(std::move(ring));
    }
    m.extraAt = [](const dvec3& p) {
        const Section s = bodyAt(p.z);
        return Extra{s.half > 1e-6 ? float(p.x / s.half) : 0.0f, s.above > 1e-6 ? float((p.y - s.chine) / s.above) : 0.0f, 0.0f, kBodyZone};
    };
    for (size_t s = 0; s + 1 < rings.size(); ++s) {
        const size_t n = rings[s].size();
        for (size_t i = 0; i < n; ++i) {
            const size_t j = (i + 1) % n;
            const dvec3 a = rings[s][i], b = rings[s][j], c = rings[s + 1][j], d = rings[s + 1][i];
            const bool above = owner[i] <= kStrakeTop && owner[j] <= kStrakeTop;
            m.face(a, d, c, above ? kPaint : kTile, above ? kHullPart : kTilePart);
            m.face(a, c, b, above ? kPaint : kTile, above ? kHullPart : kTilePart);
        }
    }
    // The stern is closed by a flat wall, from which the tail engine stands out.
    m.extraAt = nullptr;
    m.extra = {0, 0, 0, kPlainZone};
    const std::vector<dvec3>& last = rings.back();
    const dvec3 centre(0, bodyAt(kSternZ).chine + 0.3, kSternZ);
    for (size_t i = 0; i < last.size(); ++i) m.faceTowards(centre, last[i], last[(i + 1) % last.size()], kPaintDark, kHullPart, {0, 0, 1});
}

// A blade, a wing's or a fin's, along the frame's z axis from its root: x runs along the chord, y
// across its thickness. Its section is kBlade; its tip is cut square.
void buildBlade(MeshBuilder& m, const Frame& f, double span, double rootChord, double tipChord, double sweep, double rootThick, double tipThick, int steps) {
    std::vector<Ring> rings;
    for (int k = 0; k <= steps; ++k) {
        const double q = double(k) / steps, chord = lerp(rootChord, tipChord, q), thick = lerp(rootThick, tipThick, q);
        Ring ring{q * span, {}, 0.0};
        for (const auto& p : kBlade) ring.outline.push_back({sweep * q + chord * p[0], thick * p[1]});
        rings.push_back(std::move(ring));
    }
    m.loft(rings, kPaint, f, kHullPart, false, true);
}

// An octagon of the given half width and height, its corners cut by `chamfer`.
Ring octagon(double z, double halfWidth, double halfHeight, double chamfer, double radius) {
    return {z,
            {{halfWidth, halfHeight - chamfer}, {halfWidth - chamfer, halfHeight}, {-halfWidth + chamfer, halfHeight}, {-halfWidth, halfHeight - chamfer},
             {-halfWidth, -halfHeight + chamfer}, {-halfWidth + chamfer, -halfHeight}, {halfWidth - chamfer, -halfHeight}, {halfWidth, -halfHeight + chamfer}},
            radius};
}

// An engine: the glowing inside of its bell with a plug in its throat. A main engine is closed by a
// ring of overlapping petals behind a heat shield; the tail engine shows its bell, with its hoops and
// the struts that hold it.
void buildEngine(MeshBuilder& m, const double* en, bool fine, bool petals) {
    Frame f;
    f.o = {en[0], en[1], 0};
    const double r = en[3], mouth = en[2];
    const int sides = fine ? 48 : 16;
    auto at = [&](double radii) { return mouth - radii * r; };
    const dvec3 axis = f.o;
    m.extraAt = [axis, mouth, r](const dvec3& p) {
        return Extra{float(std::atan2(p.y - axis.y, p.x - axis.x) / (2 * kPi) + 0.5), float(1.0 - (mouth - p.z) / (1.85 * r)), 0.0f, float(r)};
    };
    if (petals) {
        // The petals: each a curved plate with a rib down its back, the ring of them narrowing a
        // little to the mouth.
        const int count = fine ? 18 : 9;
        const double z0 = mouth - 1.30, z1 = mouth + 0.02, r0 = r + 0.10, r1 = r + 0.035;
        for (int k = 0; k < count; ++k) {
            const double a = 2 * kPi * (k + 0.5) / count;
            const dvec3 radial(std::cos(a), std::sin(a), 0), tangent(-std::sin(a), std::cos(a), 0);
            const dvec3 from = axis + radial * r0 + dvec3(0, 0, z0), to = axis + radial * r1 + dvec3(0, 0, z1);
            const dvec3 along = normalize(to - from), out = normalize(cross(along, tangent));
            const double width = (r0 + r1) * kPi / count;
            const dvec3 outward = dot(out, radial) > 0 ? out : -out;
            m.box(Frame{(from + to) * 0.5, tangent, outward, along}, {0.50 * width, 0.035, 0.5 * length(to - from)}, 0.012, kDarkSteel, kBellPart);
            if (fine) m.box(Frame{(from + to) * 0.5 + outward * 0.045, tangent, outward, along}, {0.045, 0.025, 0.5 * length(to - from) - 0.08}, 0.01, kDarkSteel, kBellPart);
        }
        // Between the petals and the lip of the bell, a flat ring.
        m.revolve(f, {{mouth, r1 - 0.03}, {mouth, r}}, kDarkSteel, kBellPart, sides);
    } else {
        m.revolve(f, {{at(2.2), 0.62 * r}, {at(1.95), 0.56 * r}, {at(1.7), 0.60 * r}, {at(1.2), 0.74 * r}, {at(0.6), 0.90 * r}, {at(0.15), 0.985 * r}, {at(0.0), r}},
                  kDarkSteel, kBellPart, sides);
    }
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
    // A raised armour plate lying on a frame (x and z across the skin, y out of it), each with a shade
    // of its own.
    int plates = 0;
    auto armour = [&](const Frame& f, double halfX, double halfZ, Color tint) {
        m.extraAt = nullptr;
        m.extra = {float(double(mix64(uint64_t(++plates)) >> 11) * 0x1.0p-53), 0, 0, kArmourZone};
        const int corners = m.corners;
        m.corners = 2;
        m.box(Frame{f.o + f.ay * 0.02, f.ax, f.ay, f.az}, {halfX, 0.035, halfZ}, 0.03, tint, kHullPart);
        m.corners = corners;
        plain();
    };
    // A grille: a dark plate across which stand thin slats.
    auto grille = [&](const Frame& f, double halfX, double halfZ, int slats) {
        const int corners = m.corners;
        m.corners = 1;
        m.box(Frame{f.o + f.ay * 0.012, f.ax, f.ay, f.az}, {halfX, 0.012, halfZ}, 0.008, kPaintDark, kDarkPart);
        for (int k = 0; k < slats; ++k) {
            const double z = -halfZ + (2 * halfZ) * (k + 0.5) / slats;
            m.box(Frame{f.o + f.ay * 0.035 + f.az * z, f.ax, f.ay, f.az}, {halfX - 0.03, 0.022, 0.35 * halfZ / slats}, 0.006, kDarkSteel, kMetalPart);
        }
        m.corners = corners;
    };

    buildHull(m, fine);

    // The canopy's coaming and the fairing behind it, in the hull's darker colour. The glass comes
    // last (see the end).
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
            rings.push_back(span(z, std::max(hullTop(0, z) - 0.06, std::min(sight(z), lerp(hullTop(0, z) - 0.06, sill(front), rise))), deep, lerp(0.20, kCanopy[0][1], std::sqrt(rise)), lerp(0.40, 0.85 * kCanopy[0][1], rise), 0.05));
        }
        for (const auto& c : kCanopy) rings.push_back(span(ez + c[0], sill(ez + c[0]), deep, c[1], 0.85 * c[1], 0.05));
        plain();
        m.loft(rings, kPaintDark, Frame{}, kHullPart, true, true);
        // The fairing: from the back of the glass, the canopy's girth falls to the spine.
        rings.clear();
        const auto& last = kCanopy[std::size(kCanopy) - 1];
        const int steps = fine ? 16 : 5;
        for (int k = 0; k <= steps; ++k) {
            const double t = double(k) / steps, z = lerp(ez + last[0], kCanopyZ1, t), fall = smoothstep(0.0, 1.0, std::pow(t, 0.7));
            const double top = lerp(ey + last[2], hullTop(0.5, z) + 0.30, fall), halfTop = lerp(last[3], 0.24, fall), halfBottom = lerp(last[1], 0.42, fall);
            const double foot = glassFoot(last[0]), bottom = std::min(ey + foot, hullTop(halfBottom, z) - 0.2);
            rings.push_back(span(z, top, bottom, halfTop, halfBottom + 0.5 * (ey + foot - bottom) * (halfBottom - halfTop) / std::max(top - ey - foot, 0.3),
                                 lerp(last[4], 0.06, fall)));
        }
        m.loft(rings, kPaintDark, Frame{}, kHullPart, false, true);
        // Either side of the glass, a faceted cheek runs from the foot of the windscreen to the
        // fairing, its top along the sill, and falls outwards to the shoulder: the canopy sits in it.
        const Curve glassHalf([] {
            std::vector<Point> p;
            for (const auto& c : kCanopy) p.push_back({c[0], c[1]});
            return p;
        }());
        for (double side : {-1.0, 1.0}) {
            rings.clear();
            const int along = fine ? 22 : 6;
            const double z0 = ez + kCanopy[0][0] + 0.05, z1 = kCanopyZ1 - 0.4;
            for (int k = 0; k <= along; ++k) {
                const double t = double(k) / along, z = lerp(z0, z1, t), rel = z - ez;
                const double grow = smoothstep(0.0, 0.10, t), fall = smoothstep(0.55, 1.0, t);
                const double inner = glassHalf(std::min(rel, kCanopy[std::size(kCanopy) - 1][0])) - 0.03 - 0.5 * fall;
                const double out = inner + 0.85 * grow * (1.0 - 0.6 * fall);
                const double top = lerp(sill(std::min(z, ez + kCanopy[std::size(kCanopy) - 1][0])) - 0.01, hullTop(inner, z) + 0.04, fall);
                const double low = hullTop(out, z) - 0.04, floor = std::min(hullTop(inner - 0.3, z), top) - 0.35;
                rings.push_back({z, {{side * inner, top}, {side * (inner + 0.10 * grow), top + 0.0}, {side * out, low}, {side * (inner - 0.3), floor}}, 0.0});
            }
            m.extra = {0, 0, 0, kPlainZone};
            m.loft(rings, kPaint, Frame{}, kHullPart, true, true);
        }
    }
    // A dark armoured spine runs aft from the canopy to the tail, broken by the docking ring.
    auto spineTop = [](double z) { return hullTop(0.5, z) + 0.26; };
    auto spine = [&](double z0, double z1) {
        std::vector<Ring> rings;
        const int steps = fine ? std::max(4, int((z1 - z0) / 0.7)) : 3;
        for (int k = 0; k <= steps; ++k) {
            const double t = double(k) / steps, z = lerp(z0, z1, t);
            const double h = 0.03 + 0.30 * smoothstep(0.0, std::min(0.3, 1.2 / (z1 - z0)), t) * smoothstep(1.0, 1.0 - std::min(0.3, 1.6 / (z1 - z0)), t);
            rings.push_back(trapeze(z, hullTop(0.5, z) - 0.07 + 0.5 * h, 0.24, 0.42, 0.5 * h + 0.03, 0.05));
        }
        m.loft(rings, kPaintDark, Frame{}, kHullPart, true, true);
    };
    spine(kCanopyZ1 - 0.9, -5.75);
    spine(-3.25, 16.6);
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

    // Along each flank, on the strake, a sponson: the duct from an intake beside the cockpit back to
    // the engine's housing. Its mouth is raked, top and outer edge forward, with an orange lip.
    for (double side : {-1.0, 1.0}) {
        constexpr double kMouthZ = -9.6, kEndZ = 2.2, kHeight = 0.95;
        auto section = [side](double z, double inset) {
            const Section s = bodyAt(z);
            const double c = s.chine, e = s.half + strakeAt(z) - 0.07, h = kHeight - inset;
            const double inner = flankX(z, std::min((kHeight + 0.05) / s.above, 1.0)) - 0.2;
            const std::array<Point, 5> p = {{{s.half - 0.25, c + 0.03 + inset}, {e - inset, c + 0.03 + inset}, {e - inset, c + 0.62 * h}, {e - 0.18 - inset, c + h}, {inner, c + h + 0.05}}};
            std::vector<dvec3> row;
            for (const Point& q : p) row.push_back({side * q[0], q[1], z});
            return row;
        };
        // The mouth leans: its top and its outer edge stand forward of its foot.
        auto raked = [side](std::vector<dvec3> row, double rake) {
            const double c = bodyAt(row[0].z).chine, x0 = std::fabs(row[0].x);
            for (dvec3& p : row) p.z -= rake * (0.55 * (p.y - c) / kHeight + 0.35 * std::max(std::fabs(p.x) - x0, 0.0));
            return row;
        };
        auto shift = [](std::vector<dvec3> row, double dz) {
            for (dvec3& p : row) p.z += dz;
            return row;
        };
        const std::vector<dvec3> lip = raked(section(kMouthZ, 0.07), 1.0), mouth = raked(section(kMouthZ, 0.0), 1.0);
        m.extra = {0, 0, 0, kPlainZone};
        m.sweep({lip, mouth, shift(mouth, 0.10)}, kPaint, kAccentPart, false, false);
        std::vector<std::vector<dvec3>> body = {shift(mouth, 0.10)};
        const int steps = fine ? 24 : 5;
        for (int k = 1; k <= steps; ++k) {
            const double t = double(k) / steps, z = lerp(kMouthZ + 0.7, kEndZ, t);
            body.push_back(raked(section(z, 0.0), std::max(0.0, 1.0 - 4.0 * t)));
        }
        m.sweep(body, Paint(kPaint, kGunmetalTint, kTile), kHullPart, false, true);
        m.sweep({lip, shift(lip, 1.3)}, kDarkSteel, kDarkPart, false, true, true);
        if (fine) {
            // Vanes across the mouth, and on the sponson's top, vents.
            for (int k = 1; k <= 2; ++k) {
                std::vector<dvec3> vane = shift(raked(section(kMouthZ, 0.07 + 0.29 * k), 1.0), 0.35);
                m.sweep({vane, shift(vane, 0.03)}, kDarkSteel, kDarkPart, true, true);
            }
            for (double z : {-6.4, -3.0}) {
                const double y = bodyAt(z).chine + kHeight - 0.01, x = bodyAt(z).half;
                grille(Frame{{side * x, y, z}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, 0.20, 1.1, 10);
            }
            buildThrusters(m, Frame{{side * (bodyAt(-1.2).half + strakeAt(-1.2) - 0.07), bodyAt(-1.2).chine + 0.45, -1.2}, {side, 0, 0}, {0, 1, 0}, {0, 0, 1}});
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
        const int steps = fine ? 16 : 4;
        const double stretch = std::sqrt(1 + kWingDroop * kWingDroop);
        for (int k = 0; k <= steps; ++k) {
            const double x = lerp(kWingRootX, kWingTipX, double(k) / steps), le = leadingEdge(x), te = trailingEdge(x), t = wingThickness(x);
            Ring ring{(x - kWingRootX) * stretch, {}, 0.0};
            for (const auto& p : kBlade) ring.outline.push_back({le + (te - le) * p[0], t * p[1]});
            rings.push_back(std::move(ring));
        }
        m.extraAt = [side](const dvec3& p) {
            const double ax = std::fabs(p.x), le = leadingEdge(ax), te = trailingEdge(ax);
            return Extra{float((p.z - le) / (te - le)), float((ax - kWingRootX) / (kWingTipX - kWingRootX)), float(side), kWingZone};
        };
        const size_t from = m.verts.size();
        m.loft(rings, kPaint, f, kHullPart, false, true);
        m.underside(from, -0.5);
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
        buildBlade(m, w, kWingletSpan, rootChord, 1.3, 1.7, 0.15, 0.07, fine ? 6 : 2);
        plain();
        const double y = wingPlane(kWingTipX);
        const Frame pod{{side * (kWingTipX + 0.02), y, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        m.extraAt = nullptr;
        m.extra = {0, 0, 0, kPlainZone};
        m.revolve(pod, {{kWingTipLeZ + 0.40, 0.13}, {kWingTipLeZ + 1.0, 0.15}, {kWingTipTeZ - 0.4, 0.15}, {kWingTipTeZ, 0.10}}, kPaintDark, kHullPart, fine ? 16 : 6);
        m.extra = {kSteadyLamp, 0, 0, 0};
        m.revolve(pod, {{kWingTipLeZ + 0.10, 0.0}, {kWingTipLeZ + 0.15, 0.07}, {kWingTipLeZ + 0.26, 0.115}, {kWingTipLeZ + 0.40, 0.13}}, side < 0 ? kRed : kGreen, kLightPart, fine ? 16 : 6);
        lamp({side * (kWingTipX + 0.1), y, kWingTipLeZ + 0.2}, side < 0 ? kRed : kGreen, kSteadyLamp, 0.9);
        m.extra = {kStrobeLamp, 0, 0, 0};
        m.revolve(pod, {{kWingTipTeZ, 0.10}, {kWingTipTeZ + 0.18, 0.07}, {kWingTipTeZ + 0.26, 0.0}}, kWhite, kLightPart, fine ? 16 : 6);
        lamp({side * (kWingTipX + 0.1), y, kWingTipTeZ + 0.22}, kWhite, kStrobeLamp, 2.2);
        plain();
        // Under the wing, on a pylon, a long pod of eight facets: sensors and fuel.
        {
            constexpr double kPodX = 6.0, kPodDrop = 0.62;
            const double y = wingSkin(kPodX, 7.0, false) - kPodDrop;
            const Frame pod{{side * kPodX, y, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            const int facets = 8;
            m.extra = {0, 0, 0, kPlainZone};
            m.revolve(pod, {{3.9, 0.20}, {4.6, 0.31}, {5.4, 0.36}, {9.9, 0.36}, {10.8, 0.29}, {11.3, 0.17}, {11.3, 0.0}}, kPaint, kHullPart, facets);
            m.revolve(pod, {{2.7, 0.0}, {2.85, 0.06}, {3.4, 0.15}, {3.9, 0.20}}, kPaintDark, kHullPart, facets);
            m.revolve(pod, {{5.4, 0.362}, {5.55, 0.362}}, kPaint, kAccentPart, facets);
            const double top = wingSkin(kPodX, 7.0, false);
            m.box(Frame{{side * kPodX, 0.5 * (top + y + 0.3), 7.4}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {0.05, 0.5 * (top - y - 0.3) + 0.08, 2.0}, 0.02, kPaintDark, kHullPart);
            if (fine) {
                m.revolve(Frame{{side * kPodX, y, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {{11.3, 0.12}, {11.45, 0.10}, {11.45, 0.0}}, kDarkSteel, kMetalPart, 12);
                m.revolve(Frame{{side * kPodX, y - 0.30, 0}, {1, 0, 0}, {0, 0, -1}, {0, -1, 0}}, {{0.0, 0.10}, {0.05, 0.09}, {0.09, 0.05}, {0.1, 0.0}}, kGlass, kLensPart, 12);
            }
        }
        // Under the wing, the fairings of the tracks its flaps run on.
        for (double x : {5.2, 7.2}) {
            if (!fine) break;
            std::vector<Ring> track;
            const double te = trailingEdge(x);
            const double shape[][3] = {{-2.6, 0.03, 0.02}, {-2.0, 0.10, 0.10}, {-0.8, 0.12, 0.13}, {0.0, 0.09, 0.08}, {0.45, 0.02, 0.02}};
            for (const auto& s : shape) {
                const double z = te + s[0];
                track.push_back(rectangle(z, side * x, wingSkin(x, std::min(z, te - 0.05), false) - 0.6 * s[2], s[1], s[2], 0.8 * s[1]));
            }
            m.loft(track, kTile, Frame{}, kTilePart, true, true);
        }
        // A landing light under each side of the bow, in the strake's root.
        const dvec3 under(side * 2.75, hullBottom(2.75, -7.0) - 0.03, -7.0);
        light(under - dvec3(0.16, 0.03, 0.10), under + dvec3(0.16, 0.03, 0.10), kWhite, kLandingLamp, 1.8);
    }

    // The engines' housings, the intakes that feed them ahead, and their fins.
    for (double side : {-1.0, 1.0}) {
        const Frame f{{side * kHousingX, kHousingY, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        std::vector<Ring> rings;
        for (const auto& h : kHousing) rings.push_back(octagon(h[0], h[1], h[2], h[3], 0.06));
        m.extraAt = [side](const dvec3& p) {
            return Extra{float(std::atan2(p.y - kHousingY, (p.x - side * kHousingX) * side) / (2 * kPi) + 0.5), float((p.z - kHousingZ0) / (kHousingZ1 - kHousingZ0)),
                         float(side), kHousingZone};
        };
        const size_t from = m.verts.size();
        m.loft(rings, kPaint, f, kHullPart, true, false);
        m.underside(from, -0.6);
        // Its end: a flat rim from the octagon in to the round opening, dark from the heat.
        {
            const auto& h = kHousing[std::size(kHousing) - 1];
            const std::vector<Point> outline = MeshBuilder::rounded(octagon(h[0], h[1], h[2], h[3], 0.06), m.corners);
            m.extra = {0, 0, 0, kPlainZone};
            for (size_t i = 0; i < outline.size(); ++i) {
                const Point a = outline[i], b = outline[(i + 1) % outline.size()];
                const double la = std::hypot(a[0], a[1]), lb = std::hypot(b[0], b[1]);
                const dvec3 pa = f.at(a[0], a[1], h[0]), pb = f.at(b[0], b[1], h[0]);
                const dvec3 qa = f.at(a[0] / la * kShroudR, a[1] / la * kShroudR, h[0]), qb = f.at(b[0] / lb * kShroudR, b[1] / lb * kShroudR, h[0]);
                m.faceTowards(pa, pb, qb, kPaintDark, kHullPart, {0, 0, 1});
                m.faceTowards(pa, qb, qa, kPaintDark, kHullPart, {0, 0, 1});
            }
        }
        plain();
        if (fine) {
            // Raised bands round the housing: an orange one behind its nose, and three of bare metal
            // that carry the heat away round the nozzle.
            const auto band = [&](double z, double half, double lift, Color c, float part) {
                const auto& h = kHousing[4];
                const double shrink = z > 16.6 ? (z - 16.6) / (kHousingZ1 - 16.6) * 0.07 : 0.0;
                m.loft({octagon(z - half, h[1] - shrink + lift, h[2] - shrink + lift, h[3], 0.03), octagon(z + half, h[1] - shrink + lift, h[2] - shrink + lift, h[3], 0.03)},
                       c, f, part, true, true);
            };
            band(3.25, 0.10, 0.03, kPaint, kAccentPart);
            for (double z : {16.75, 17.25, 17.75}) band(z, 0.11, 0.045, kDarkSteel, kMetalPart);
        }
        // Inside the opening, a dark sleeve round the petals, and a ribbed heat ring standing out of the rim.
        m.revolve(f, {{kHousingZ1, kShroudR}, {kHousingZ1 - 1.6, kShroudR}}, kDarkSteel, kDarkPart, round);
        m.revolve(f, {{kHousingZ1, kShroudR + 0.09}, {kHousingZ1 + 0.10, kShroudR + 0.09}, {kHousingZ1 + 0.12, kShroudR + 0.06}, {kHousingZ1 + 0.17, kShroudR + 0.06},
                      {kHousingZ1 + 0.19, kShroudR + 0.09}, {kHousingZ1 + 0.27, kShroudR + 0.09}, {kHousingZ1 + 0.29, kShroudR - 0.01}, {kHousingZ1, kShroudR - 0.01}},
                  kDarkSteel, kMetalPart, round);
        // Amber marker lights on the outer corners of the housing's end.
        for (double up : {-1.0, 1.0}) {
            const dvec3 at(side * (kHousingX + 1.30), kHousingY + up * 1.05, kHousingZ1 - 0.12);
            light(at - dvec3(0.05, 0.05, 0.05), at + dvec3(0.05, 0.05, 0.08), kAmber, kSteadyLamp, 0.5);
        }
        // The stabiliser on the housing's upper outer corner, and a ventral fin under it.
        Frame fin;
        fin.o = {side * kFinX, kFinRootY, kFinRootZ};
        fin.ax = {0, 0, 1};
        fin.az = {side * std::sin(kFinCant), std::cos(kFinCant), 0};
        fin.ay = cross(fin.az, fin.ax);
        m.extraAt = [fin, side](const dvec3& p) {
            const double q = saturate(dot(p - fin.o, fin.az) / kFinSpan);
            return Extra{float((dot(p - fin.o, fin.ax) - kFinSweep * q) / lerp(kFinRootChord, kFinTipChord, q)), float(q), float(side), kFinZone};
        };
        buildBlade(m, fin, kFinSpan, kFinRootChord, kFinTipChord, kFinSweep, 0.32, 0.10, fine ? 8 : 2);
        plain();
        // A white light at the top of each stabiliser's trailing edge.
        const dvec3 tip = fin.at(kFinSweep + kFinTipChord - 0.08, 0, kFinSpan - 0.02);
        light(tip - dvec3(0.05, 0.06, 0.06), tip + dvec3(0.05, 0.06, 0.10), kWhite, kSteadyLamp, 0.9);
        Frame ventral;
        ventral.o = {side * 3.80, kHousingY - 1.12, 12.6};
        ventral.ax = {0, 0, 1};
        ventral.az = {side * std::sin(0.5), -std::cos(0.5), 0};
        ventral.ay = cross(ventral.az, ventral.ax);
        m.extraAt = [ventral, side](const dvec3& p) {
            const double q = saturate(dot(p - ventral.o, ventral.az) / 1.05);
            return Extra{float((dot(p - ventral.o, ventral.ax) - 2.2 * q) / lerp(4.2, 1.6, q)), float(q), float(3 * side), kFinZone};
        };
        buildBlade(m, ventral, 1.05, 4.2, 1.6, 2.2, 0.22, 0.08, fine ? 4 : 1);
        plain();
        if (fine) {
            // Radiators on top of the housing: thin fins standing in a row on a dark plate.
            const Frame top{{side * kHousingX, kHousingTop, 7.0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            grille(top, 0.78, 2.1, 15);
            // White armour over the front of the housing and over its back, and along its outer flank
            // above the wing.
            armour(Frame{{side * kHousingX, kHousingTop, 3.75}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, 0.86, 0.85, kPaint);
            armour(Frame{{side * (kHousingX - 0.12), kHousingTop, 11.8}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, 0.72, 1.6, kPaint);
            // Along its outer flank above the wing, plates and the louvres of the heat exchangers in turn.
            for (int k = 0; k < 5; ++k) {
                const Frame at{{side * (kHousingX + 1.50), kHousingY + 0.60, 5.5 + 2.3 * k}, {0, 1, 0}, {side, 0, 0}, {0, 0, 1}};
                if (k % 2) grille(at, 0.22, 1.0, 9);
                else armour(at, 0.22, 1.06, kGunmetalTint);
            }
            // Thrusters on the outer flank of the housing, aft.
            buildThrusters(m, Frame{{side * (kHousingX + 1.50), kHousingY + 0.10, 17.0}, {side, 0, 0}, {0, 1, 0}, {0, 0, 1}});
            // Vents along the housing's lower outer corner, under the wing.
            for (int k = 0; k < 3; ++k) {
                const dvec3 out = normalize(dvec3(side, -1, 0));
                grille(Frame{{side * (kHousingX + 1.24), kHousingY - 1.19, 5.2 + 3.4 * k}, normalize(dvec3(1, side, 0)), out, {0, 0, 1}}, 0.16, 0.9, 6);
            }
        }
    }
    for (int e = 0; e < 3; ++e) buildEngine(m, kEngines[e], fine, e < 2);
    plain();
    {
        // The tail engine's shroud, out of the stern between the housings, and a white light above it
        // at the end of the spine.
        const Frame f{{0, kEngines[2][1], 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        m.revolve(f, {{kSternZ - 0.3, 0.98}, {kSternZ + 0.5, 0.95}, {kSternZ + 1.15, 0.80}, {kSternZ + 1.22, 0.66}, {kSternZ + 1.22, 0.52}}, kPaintDark, kHullPart, round);
        const dvec3 at(0, spineTop(16.4) - 0.1, 16.65);
        light(at - dvec3(0.08, 0.06, 0.03), at + dvec3(0.08, 0.06, 0.03), kWhite, kSteadyLamp, 0.8);
    }

    if (fine) {
        // Armour along the shoulders, raised over the skin.
        for (double side : {-1.0, 1.0})
            for (const auto& zz : {std::array<double, 2>{-13.7, -10.3}, std::array<double, 2>{-10.1, -6.7}, std::array<double, 2>{-2.6, 0.7},
                                   std::array<double, 2>{0.9, 4.3}, std::array<double, 2>{4.5, 8.2}}) {
                const double z = 0.5 * (zz[0] + zz[1]), w = bodyAt(z).half;
                const Frame h = onHull(side * 0.52 * w, z, true);
                armour(h, 0.24 * w, 0.5 * (zz[1] - zz[0]), kPaint);
            }
        // Dark armour strips along the flanks ahead of the door.
        for (double side : {-1.0, 1.0}) {
            for (const auto& zz : {std::array<double, 2>{-16.6, -14.2}, std::array<double, 2>{-14.0, -12.1}}) {
                const double z = 0.5 * (zz[0] + zz[1]);
                const Frame h = onFlank(side, z, 0.47);
                armour(Frame{h.o, h.ay, h.ax, h.az}, 0.17 * bodyAt(z).above, 0.5 * (zz[1] - zz[0]), kPaintDark);
            }
        }
        // Thrusters at the bow, and two probes at the nose.
        for (double side : {-1.0, 1.0}) {
            buildThrusters(m, onFlank(side, -19.6, 0.42));
            const dvec3 root = onFlank(side, -21.4, 0.25).o;
            m.rod(root - dvec3(side * 0.05, 0, 0), root + dvec3(side * 0.13, -0.02, -0.16), 0.022, kSteel, kMetalPart, 8);
            m.rod(root + dvec3(side * 0.13, -0.02, -0.16), root + dvec3(side * 0.13, -0.02, -0.95), 0.016, kSteel, kMetalPart, 8);
        }
        const Frame bow = onHull(0, -20.8, true);
        buildThrusters(m, Frame{bow.o, bow.ay, bow.az, bow.ax});
        // Louvres over the machinery aft, on either shoulder.
        for (double side : {-1.0, 1.0}) {
            const double z = 12.4;
            grille(onHull(side * 0.50 * bodyAt(z).half, z, true), 0.34, 2.3, 16);
        }
        // Ribs across the spine.
        for (double z = -2.6; z < 16.0; z += 1.15) {
            if (std::fabs(z - kDishZ) < 0.6 || std::fabs(z + 1.0) < 0.4) continue;
            const double y = hullTop(0.5, z) - 0.07 + 0.33;
            m.box(Frame{{0, y, z}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {0.27, 0.035, 0.06}, 0.015, kDarkSteel, kMetalPart);
        }
        // Small hatches on the deck either side of the spine, with their handles.
        for (double side : {-1.0, 1.0})
            for (double z : {-11.6, -8.9, -1.6, 2.4, 6.1, 9.4}) {
                const Frame h = onHull(side * 0.66, z, true);
                armour(h, 0.13, 0.38, kPaint);
                m.rod(h.o + h.ay * 0.075 + h.az * -0.12, h.o + h.ay * 0.075 + h.az * 0.12, 0.012, kDarkSteel, kMetalPart, 6);
            }
        // On each wing a fence near the tip, and dark armour over the root.
        for (double side : {-1.0, 1.0}) {
            std::vector<Ring> fence;
            const double x = 7.4, le = leadingEdge(x), te = trailingEdge(x);
            for (double u : {0.0, 0.08, 0.5, 0.62}) {
                const double z = le - 0.15 + (te - le) * u, top = wingSkin(x, std::max(z, le + 0.02), true), h = u < 0.04 || u > 0.6 ? 0.02 : 0.14;
                fence.push_back(rectangle(z, side * x, top + h - 0.02, 0.018, h, 0.01));
            }
            m.extra = {0, 0, 0, kPlainZone};
            m.loft(fence, kPaintDark, Frame{}, kHullPart, true, true);
            for (const auto& at : {std::array<double, 3>{4.9, 7.6, 1.3}, std::array<double, 3>{4.9, 10.4, 1.2}, std::array<double, 3>{5.8, 13.0, 0.9}}) {
                const double z = at[1], e = 0.05, x0 = at[0];
                const dvec3 o(side * x0, wingSkin(x0, z, true), z);
                const dvec3 dz = normalize(dvec3(0, wingSkin(x0, z + e, true) - wingSkin(x0, z - e, true), 2 * e));
                const dvec3 dx = normalize(dvec3(side * 2 * e, wingSkin(x0 + e, z, true) - wingSkin(x0 - e, z, true), 0));
                const dvec3 up = normalize(cross(dz, dx)) * (side > 0 ? 1.0 : -1.0);
                armour(Frame{o, dx, up.y > 0 ? up : -up, dz}, 0.55, at[2], kGunmetalTint);
            }
        }
        // Two keels under the belly.
        for (double side : {-1.0, 1.0})
            for (double z = -12.6; z < -1.0; z += 2.9) {
                const Frame h = onHull(side * 0.95, z + 1.35, false);
                m.box(Frame{h.o + h.ay * 0.08, h.ax, h.ay, h.az}, {0.035, 0.10, 1.3}, 0.02, kDarkSteel, kMetalPart);
            }
        // Sensors: a dark dome under the chin, and two small ones on the spine.
        {
            const Frame chin{{0, hullBottom(0, -17.6) + 0.02, -17.6}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
            m.revolve(chin, {{0.0, 0.46}, {0.05, 0.46}, {0.05, 0.40}, {0.16, 0.37}, {0.27, 0.27}, {0.33, 0.14}, {0.35, 0.0}}, kGlass, kLensPart, 32);
            m.revolve(chin, {{-0.01, 0.52}, {0.06, 0.50}, {0.06, 0.45}, {-0.01, 0.45}}, kDarkSteel, kMetalPart, 32);
            for (double z : {-1.9, 13.6}) {
                const Frame dome{{0, spineTop(z) - 0.03, z}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
                m.revolve(dome, {{0.0, 0.20}, {0.06, 0.20}, {0.12, 0.15}, {0.17, 0.08}, {0.19, 0.0}}, kGlass, kLensPart, 20);
            }
        }
        // Aerials: two blades on the spine, one under the bow, and a whip.
        for (double z : {0.8, 9.6}) {
            const Frame f{{0, spineTop(z) - 0.04, z}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}};
            m.loft({rectangle(0.0, 0, 0, 0.024, 0.26, 0.02), rectangle(0.52, 0, 0.22, 0.012, 0.10, 0.01)}, kPaintDark, f, kHullPart, false, true);
        }
        {
            const Frame f{{0, hullBottom(0, -8.0) + 0.02, -8.0}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
            m.loft({rectangle(0.0, 0, 0, 0.024, 0.24, 0.02), rectangle(0.42, 0, 0.18, 0.012, 0.09, 0.01)}, kTile, f, kTilePart, false, true);
        }
        m.rod({0.20, spineTop(7.2) - 0.1, 7.2}, {0.20, spineTop(7.2) + 1.45, 7.6}, 0.013, kSteel, kMetalPart, 6);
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
        const Frame up{{0, spineTop(-1.0) - 0.03, -1.0}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}};
        m.extra = {kBeaconLamp, 0.0f, 0, 0};
        m.revolve(up, {{0.0, 0.11}, {0.07, 0.10}, {0.13, 0.06}, {0.15, 0.0}}, kRed, kLightPart, 14);
        lamp(up.at(0, 0, 0.12), kRed, kBeaconLamp, 2.4, 0.0);
        const Frame down{{0, hullBottom(0, 5.0) + 0.01, 5.0}, {1, 0, 0}, {0, 0, 1}, {0, -1, 0}};
        m.extra = {kBeaconLamp, 0.5f, 0, 0};
        m.revolve(down, {{0.0, 0.11}, {0.07, 0.10}, {0.13, 0.06}, {0.15, 0.0}}, kRed, kLightPart, 14);
        lamp(down.at(0, 0, 0.12), kRed, kBeaconLamp, 2.4, 0.5);
        plain();
    }

    // Landing gear: one leg under the bow, one under each housing.
    const dvec3 noseLeg(0, hullBottom(0, -14.2) + 0.10, -14.2);
    buildLeg(m, noseLeg, -1.0, fine);
    for (double side : {-1.0, 1.0}) buildLeg(m, {side * kHousingX, kHousingBottom + 0.14, 9.5}, 1.0, fine);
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

// The livery, painted by zone (see ShipModel::plating): the body white over gunmetal, its strake
// dark; the fins, the engines' housings, the wings and the armour plates each their own way.
const char* kPlating = R"(
        if (zone < 0.5) {
            // The body. a runs across, 1 at the chine and more on the strake; b runs up, 0 at the chine
            // and 1 on the deck.
            float a = vExtra.x, b = vExtra.y, ax = abs(P.x);
            float strake = above(1.0, abs(a));
            // Plates in courses round the girth, drawn together towards the nose.
            float girth = atan(pow(max(abs(a), 1e-4), 1.3), pow(max(b, 1e-4), 1.3)) * sign(a);
            vec3 pan = panels(vec2(P.z, girth * 4.2), vec2(3.4, 1.5));
            joint = pan.xy;
            rivet = pan.z;
            // The two colours: white above, gunmetal on the upper flanks from a slanted cut behind the
            // nose to the stern, with an orange line along the crease over them.
            // The two colours: white above, gunmetal low on the flanks, rising on the slant to the
            // crease at the nose and aft, with an orange line over it.
            float split = 0.27 + 0.36 * min(clamp((-15.6 - P.z) / 3.2, 0.0, 1.0) + clamp((P.z - 3.0) / 3.0, 0.0, 1.0), 1.0);
            float flank = 1.0 - above(split, b);
            paint = mix(paint, kGunmetal, flank);
            sheen = mix(sheen, 0.46, flank);
            float pin = between(split + 0.035, split + 0.060, b) * above(-19.6, P.z) * (1.0 - above(0.62, b)) * (1.0 - strake);
            paint = mix(paint, kAccentPaint, pin);
            // The strake is dark; so are the nose's tip and a wedge ahead of the canopy, against the glare.
            paint = mix(paint, kGraphite * 1.3, strake);
            sheen = mix(sheen, 0.55, strake);
            float tip = 1.0 - above(-22.55, P.z);
            float glare = (1.0 - above(0.06 + 0.40 * smoothstep(-22.6, CANOPY_Z0 + 0.5, P.z), abs(a))) * above(0.6, b) * (1.0 - above(CANOPY_Z0 + 1.2, P.z));
            paint = mix(paint, kGraphite, max(tip, glare));
            sheen = mix(sheen, 0.8, glare);
            if (b > 0.6 && strake < 0.5) {
                // Access panels on the deck, either side of the spine, each with a small stencil.
                float cell = (P.z + 0.9) / 3.3, id = floor(cell), f = (fract(cell) - 0.5) * 3.3;
                float size = 0.35 + 0.5 * hash21(vec2(id, 3.0));
                float panel = roundBox(vec2(ax - 0.66, f), vec2(0.16, size), 0.05);
                float keep = step(-12.0, P.z) * step(P.z, 15.5) * (1.0 - step(abs(P.z + 4.5), 1.3));
                lines = max(lines, keep * stroke(panel, 0.009));
                paint = mix(paint, kGraphite, keep * between(0.0, 0.025, -(ax - 0.66 - 0.05)) * between(-0.05, 0.05, f - size - 0.14) * step(0.4, hash21(vec2(id, 5.0))));
            } else if (strake < 0.5) {
                // On the flanks: service panels, and on the right the door.
                float sc = (P.z + 1.0) / 2.9, sid = floor(sc), sf = (fract(sc) - 0.5) * 2.9;
                float service = roundBox(vec2(sf, (b - 0.30) * BODY_ABOVE), vec2(0.30 + 0.35 * hash21(vec2(sid, 7.0)), 0.30), 0.05);
                float servicing = step(-16.0, P.z) * step(P.z, 15.0) * (1.0 - step(abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1)), 1.6) * step(0.0, a));
                lines = max(lines, servicing * stroke(service, 0.009));
                paint = mix(paint, kAccentPaint * 0.9, servicing * between(-0.035, -0.015, service) * step(0.7, hash21(vec2(sid, sign(a)))));
                if (a > 0.0) {
                    float door = roundBox(vec2(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1), (b - 0.5 * (DOOR_SILL + DOOR_HEAD)) * BODY_ABOVE),
                                          vec2(0.5 * (DOOR_Z1 - DOOR_Z0), 0.5 * (DOOR_HEAD - DOOR_SILL) * BODY_ABOVE), 0.12);
                    lines = max(lines, stroke(door, 0.014));
                    lines = max(lines, stroke(door - 0.09, 0.008));
                    float inDoor = 1.0 - above(0.0, door);
                    paint = mix(paint, mix(kWhitePaint, kGunmetal, 0.25), inDoor);
                    doorway = inDoor * smoothstep(0.03, 0.15, uRamp);
                    // A small window in the door, and a red handle line under it.
                    float port = roundBox(vec2(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1), (b - 0.60) * BODY_ABOVE), vec2(0.17, 0.12), 0.07);
                    pane = max(pane, 1.0 - above(0.0, port));
                    paint = mix(paint, vec3(0.55, 0.03, 0.02), inDoor * between(0.40, 0.42, b) * step(abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1)), 0.22));
                }
                // The number, on both sides of the bow, light on the gunmetal.
                vec2 uv = vec2((a > 0.0 ? -13.2 - P.z : P.z + 14.9) / 1.7, (P.y - (BOW_NUMBER_Y)) / 0.43);
                paint = mix(paint, mix(kGraphite, kWhitePaint * 0.92, flank), number(uv));
            } else {
                // Under the door the strake is the step up to it: yellow and black stripes.
                float step_ = step(0.0, a) * step(abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1)), 0.5 * (DOOR_Z1 - DOOR_Z0) + 0.15);
                paint = mix(paint, hazard(P.z + ax), step_);
            }
        } else if (zone < 1.5) {
            vec2 q = abs(nModel.y) > 0.6 ? P.zx : (abs(nModel.x) > 0.6 ? P.zy : P.xy);
            vec3 pan = panels(q, vec2(2.0, 1.1));
            joint = pan.xy;
            rivet = pan.z;
            paint *= vCol;
        } else if (zone < 2.5) {
            // A fin (vExtra.z: its side; twice that for a winglet, three times for a ventral fin): a dark
            // leading edge, its tip in colour over a thin line, the rudder, and the number.
            float c = vExtra.x, q = vExtra.y, kind = abs(vExtra.z);
            vec3 pan = panels(vec2(P.z, q * 3.0), vec2(1.8, 1.0));
            joint = pan.xy;
            rivet = pan.z;
            if (kind > 1.5) paint = kind > 2.5 ? kGunmetal : kGraphite * 1.4;
            paint = mix(paint, kGraphite * 1.6, 1.0 - above(0.05, c));
            paint = mix(paint, kGraphite, between(0.80, 0.83, q));
            paint = mix(paint, kAccentPaint, above(0.85, q));
            if (kind < 1.5) {
                lines = max(lines, stroke((c - 0.70) * 4.0, 0.010) * between(0.08, 0.80, q));
                lines = max(lines, stroke((q - 0.08) * FIN_SPAN, 0.010) * step(0.70, c));
            }
        } else if (zone < 3.5) {
            // An engine's housing: gunmetal plates, an orange ring at the front, and yellow and black
            // stripes round its end.
            float along = vExtra.y;
            vec3 pan = panels(vec2(P.z, vExtra.x * 8.6), vec2(2.6, 1.2));
            joint = pan.xy;
            rivet = pan.z;
            paint = kGunmetal;
            sheen = 0.46;
            paint = mix(paint, hazard(P.z * 1.0 + vExtra.x * 8.6), above(0.972, along) * (1.0 - above(0.995, along)));
            lines = max(lines, stroke((along - 0.30) * 16.45, 0.010) + stroke((along - 0.68) * 16.45, 0.010));
        } else if (zone < 4.5) {
            // A wing: a dark leading edge, an orange band near the tip, the moving surfaces at the
            // trailing edge, and a walkway marked out by the root.
            float u = vExtra.x, q = vExtra.y, ax = abs(P.x);
            float chord = mix(WING_ROOT_CHORD, WING_TIP_CHORD, q), fromLe = u * chord, toTe = (1.0 - u) * chord;
            vec3 pan = panels(vec2(P.z - ax / LE_SLOPE, ax), vec2(3.0, 1.4));
            joint = pan.xy;
            rivet = pan.z;
            paint = mix(paint, kGraphite * 1.5, 1.0 - above(0.85, fromLe));
            sheen = mix(sheen, 0.5, 1.0 - above(0.85, fromLe));
            paint = mix(paint, kGraphite, between(0.775, 0.79, q));
            paint = mix(paint, kAccentPaint, between(0.80, 0.855, q));
            paint = mix(paint, kGraphite * 1.4, above(0.97, q));
            float surfaces = between(0.30, 0.93, q);
            lines = max(lines, surfaces * stroke(toTe - 1.35, 0.011));
            lines = max(lines, step(toTe, 1.35) * (stroke((q - 0.30) * 6.3, 0.011) + stroke((q - 0.62) * 6.3, 0.011) + stroke((q - 0.93) * 6.3, 0.011)));
            float walk = roundBox(vec2(fromLe - 0.5 * chord, (q - 0.17) * 6.3), vec2(2.4, 0.35), 0.05);
            lines = max(lines, step(0.0, nModel.y) * stroke(walk, 0.012) * 0.8);
        } else {
            // Armour: plain plates, each a little different.
            joint = vec2(1.0, vExtra.x);
            paint *= vCol;
        }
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
    const double doorZ = 0.5 * (kDoorZ0 + kDoorZ1);
    const Section bow = bodyAt(-14.0);
    s.livery = {{"LE_SLOPE", kLeSlope}, {"WING_ROOT_CHORD", kWingRootTeZ - kWingRootLeZ}, {"WING_TIP_CHORD", kWingTipTeZ - kWingTipLeZ},
                {"CANOPY_Z0", kCanopyZ0}, {"DOOR_Z0", kDoorZ0}, {"DOOR_Z1", kDoorZ1}, {"DOOR_SILL", kDoorSill}, {"DOOR_HEAD", kDoorHead},
                {"BODY_ABOVE", bodyAt(doorZ).above}, {"BOW_NUMBER_Y", bow.chine + 0.025 * bow.above}, {"FIN_SPAN", kFinSpan},
                // The canopy's frames dark; panels of many sizes with their fasteners, a few of them
                // newer or older; the engines' insides darkened by use.
                {"GLASS_FRAME_DARK", 1.0}, {"GROOVE_DEPTH", 0.6}, {"ODD_PANELS", 1.0}, {"BELL_INSIDE_SHADE", 0.75}};
    s.plating = kPlating;
    return s;
}

}  // namespace wx::shipmesh
