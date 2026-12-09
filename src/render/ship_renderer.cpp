#include "render/ship_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "render/gl_util.h"
#include "render/site_common.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"

namespace wx {

namespace {

// Part of the ship a vertex belongs to; the shader treats each differently.
constexpr float kHullPart = 0.0f, kNozzlePart = 1.0f, kPlumePart = 2.0f, kGearPart = 3.0f, kGlassPart = 4.0f, kDishPart = 5.0f,
                kRampPart = 6.0f, kLightPart = 7.0f, kMetalPart = 8.0f, kWindowPart = 9.0f, kBayPart = 10.0f, kStripePart = 11.0f;
constexpr double kDishX = 0.0, kDishZ = 7.5;      // the vertical axis the radar turns about
constexpr double kRampZ = -3.0, kRampY = -1.0;    // the hinge of the boarding ramp
constexpr double kPlumeLength = 14.0;

struct ShipVertex {
    float px, py, pz;     // metres, ship frame: x right, y up, bow towards -z
    float nx, ny, nz;     // for a plume: z of its base, its length, unused
    float r, g, b;        // tint of the plating, or the colour itself for glass and lights
    float part;
};

struct Color {
    float r, g, b;
};
constexpr Color kPaint{1.00f, 1.00f, 1.00f}, kPaintLight{1.12f, 1.12f, 1.12f}, kPaintDark{0.62f, 0.63f, 0.66f}, kBelly{0.40f, 0.41f, 0.43f},
    kDeck{0.80f, 0.81f, 0.83f}, kTrench{0.50f, 0.51f, 0.54f}, kGlass{0.02f, 0.035f, 0.05f}, kSteel{0.55f, 0.56f, 0.58f}, kDarkSteel{0.20f, 0.20f, 0.22f},
    kNozzle{0.55f, 0.75f, 1.0f}, kRed{1.0f, 0.08f, 0.05f}, kGreen{0.05f, 1.0f, 0.20f}, kWhite{1.0f, 1.0f, 1.0f}, kWindow{1.0f, 0.82f, 0.56f};

// Where a body is placed: its own x, y and z axes in the ship's frame.
struct Frame {
    dvec3 o{0, 0, 0}, ax{1, 0, 0}, ay{0, 1, 0}, az{0, 0, 1};
    dvec3 at(double x, double y, double z) const { return o + ax * x + ay * y + az * z; }
};
using Point = std::array<double, 2>;
// One cross-section of a body: a convex outline in the frame's x-y plane, at a place along its z axis.
struct Ring {
    double z;
    std::vector<Point> outline;
    double radius;        // of the rounding of the outline's corners
};
struct Paint {
    Color top, side, bottom;
    Paint(Color all) : top(all), side(all), bottom(all) {}
    Paint(Color t, Color s, Color b) : top(t), side(s), bottom(b) {}
};

Ring trapeze(double z, double y, double halfTop, double halfBottom, double halfHeight, double radius) {
    return {z, {{halfTop, y + halfHeight}, {-halfTop, y + halfHeight}, {-halfBottom, y - halfHeight}, {halfBottom, y - halfHeight}}, radius};
}
Ring rectangle(double z, double x, double y, double halfWidth, double halfHeight, double radius) {
    return {z, {{x + halfWidth, y + halfHeight}, {x - halfWidth, y + halfHeight}, {x - halfWidth, y - halfHeight}, {x + halfWidth, y - halfHeight}}, radius};
}
Ring circle(double z, double radius, int sides = 36) {
    Ring ring{z, {}, 0.0};
    for (int i = 0; i < sides; ++i) ring.outline.push_back({radius * std::cos(2 * kPi * i / sides), radius * std::sin(2 * kPi * i / sides)});
    return ring;
}

class MeshBuilder {
public:
    // A flat triangle whose normal points away from `inside` (or towards it).
    void tri(dvec3 a, dvec3 b, dvec3 c, Color color, const dvec3& inside, float part, bool inward = false) {
        const dvec3 cr = cross(b - a, c - a);
        const double area = 0.5 * length(cr);
        if (area < 1e-10) return;
        dvec3 n = cr / (2.0 * area);
        if ((dot(n, (a + b + c) / 3.0 - inside) < 0) != inward) n = -n;
        for (const dvec3& p : {a, b, c}) {
            verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), color.r, color.g, color.b, part});
            flat_.push_back(n);
            area_.push_back(area);
        }
    }
    void quad(dvec3 a, dvec3 b, dvec3 c, dvec3 d, Color color, const dvec3& inside, float part, bool inward = false) {
        tri(a, b, c, color, inside, part, inward);
        tri(a, c, d, color, inside, part, inward);
    }
    // The outline of a ring with its corners rounded: `segments` + 1 points per corner.
    static std::vector<Point> rounded(const Ring& ring, int segments) {
        const size_t n = ring.outline.size();
        std::vector<Point> out;
        for (size_t i = 0; i < n; ++i) {
            const Point p = ring.outline[i], prev = ring.outline[(i + n - 1) % n], next = ring.outline[(i + 1) % n];
            double d1x = p[0] - prev[0], d1y = p[1] - prev[1], d2x = next[0] - p[0], d2y = next[1] - p[1];
            const double l1 = std::hypot(d1x, d1y), l2 = std::hypot(d2x, d2y);
            if (segments == 0 || l1 < 1e-9 || l2 < 1e-9) {
                for (int k = 0; k <= segments; ++k) out.push_back(p);
                continue;
            }
            d1x /= l1; d1y /= l1; d2x /= l2; d2y /= l2;
            const double angle = std::acos(clampd(-(d1x * d2x + d1y * d2y), -1.0, 1.0));      // the corner's inner angle
            double r = std::min(ring.radius, 0.45 * std::min(l1, l2) * std::tan(angle / 2));
            if (r < 1e-6 || angle > kPi - 1e-3) {
                for (int k = 0; k <= segments; ++k) out.push_back(p);
                continue;
            }
            const double t = r / std::tan(angle / 2);
            double bx = d2x - d1x, by = d2y - d1y;
            const double bl = std::hypot(bx, by);
            const double cx = p[0] + bx / bl * (r / std::sin(angle / 2)), cy = p[1] + by / bl * (r / std::sin(angle / 2));
            const double a0 = std::atan2(p[1] - d1y * t - cy, p[0] - d1x * t - cx);
            double sweep = std::atan2(p[1] + d2y * t - cy, p[0] + d2x * t - cx) - a0;
            while (sweep > kPi) sweep -= 2 * kPi;
            while (sweep < -kPi) sweep += 2 * kPi;
            for (int k = 0; k <= segments; ++k) out.push_back({cx + r * std::cos(a0 + sweep * k / segments), cy + r * std::sin(a0 + sweep * k / segments)});
        }
        return out;
    }
    // A body through a series of rings, closed at either end if asked. Faces that look up, sideways
    // and down take the paint's three colours. `inward` is for the inside of a hollow body.
    void loft(const std::vector<Ring>& rings, const Paint& paint, const Frame& frame, float part, bool capFirst, bool capLast, bool inward = false) {
        bool anyRadius = false;
        for (const Ring& r : rings) anyRadius = anyRadius || r.radius > 0;
        const int segments = anyRadius ? 5 : 0;
        std::vector<std::vector<dvec3>> points;
        std::vector<dvec3> centres;
        for (const Ring& ring : rings) {
            std::vector<dvec3> row;
            dvec3 centre;
            for (const Point& p : rounded(ring, segments)) {
                row.push_back(frame.at(p[0], p[1], ring.z));
                centre += row.back();
            }
            centres.push_back(centre / double(row.size()));
            points.push_back(std::move(row));
        }
        auto pick = [&](const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& inside) {
            dvec3 n = normalize(cross(b - a, c - a));
            if ((dot(n, (a + b + c) / 3.0 - inside) < 0) != inward) n = -n;
            return n.y > 0.6 ? paint.top : (n.y < -0.45 ? paint.bottom : paint.side);
        };
        for (size_t s = 0; s + 1 < points.size(); ++s) {
            const dvec3 inside = (centres[s] + centres[s + 1]) * 0.5;
            const size_t n = points[s].size();
            for (size_t i = 0; i < n; ++i) {
                const dvec3 a = points[s][i], b = points[s][(i + 1) % n], c = points[s + 1][(i + 1) % n], d = points[s + 1][i];
                if (length(a - b) < 1e-7 && length(c - d) < 1e-7) continue;
                const Color color = length(cross(b - a, d - a)) > 1e-9 ? pick(a, b, d, inside) : pick(b, c, d, inside);
                quad(a, b, c, d, color, inside, part, inward);
            }
        }
        const dvec3 middle = (centres.front() + centres.back()) * 0.5;
        for (int end = 0; end < 2; ++end) {
            if (!(end == 0 ? capFirst : capLast)) continue;
            const std::vector<dvec3>& row = end == 0 ? points.front() : points.back();
            const dvec3 centre = end == 0 ? centres.front() : centres.back();
            for (size_t i = 0; i < row.size(); ++i) {
                const dvec3 a = row[i], b = row[(i + 1) % row.size()];
                if (length(a - b) < 1e-7) continue;
                tri(centre, a, b, pick(centre, a, b, middle), middle, part, inward);
            }
        }
    }
    // A box with rounded edges along its z axis and chamfered ends.
    void box(const Frame& frame, const dvec3& half, double bevel, const Paint& paint, float part) {
        const double b = std::min(bevel, 0.45 * std::min(half.x, std::min(half.y, half.z)));
        if (b <= 0) {
            loft({rectangle(-half.z, 0, 0, half.x, half.y, 0), rectangle(half.z, 0, 0, half.x, half.y, 0)}, paint, frame, part, true, true);
            return;
        }
        loft({rectangle(-half.z, 0, 0, half.x - b, half.y - b, b * 0.5), rectangle(-half.z + b, 0, 0, half.x, half.y, b),
              rectangle(half.z - b, 0, 0, half.x, half.y, b), rectangle(half.z, 0, 0, half.x - b, half.y - b, b * 0.5)},
             paint, frame, part, true, true);
    }
    void box(const dvec3& lo, const dvec3& hi, double bevel, const Paint& paint, float part) {
        Frame f;
        f.o = (lo + hi) * 0.5;
        box(f, (hi - lo) * 0.5, bevel, paint, part);
    }
    // A round body along the frame's z axis through {z, radius} stations.
    void tube(const Frame& frame, const std::vector<Point>& stations, const Paint& paint, float part, bool capFirst, bool capLast, int sides = 36) {
        std::vector<Ring> rings;
        for (const Point& s : stations) rings.push_back(circle(s[0], s[1], sides));
        loft(rings, paint, frame, part, capFirst, capLast);
    }
    // Rounds the shading: every vertex takes the average, weighted by area, of the faces that meet at
    // its position and face within 40 degrees of its own face. Large flat faces stay flat, bevels and
    // round bodies lose their facets, sharp edges stay sharp.
    void smooth() {
        struct Key {
            int x, y, z;
            bool operator==(const Key& o) const { return x == o.x && y == o.y && z == o.z; }
        };
        struct KeyHash {
            size_t operator()(const Key& k) const { return size_t(hashCombine(uint64_t(uint32_t(k.x)), uint64_t(uint32_t(k.y)), uint64_t(uint32_t(k.z)))); }
        };
        std::unordered_map<Key, std::vector<uint32_t>, KeyHash> at;
        auto key = [&](size_t i) { return Key{int(std::lround(verts[i].px * 2000)), int(std::lround(verts[i].py * 2000)), int(std::lround(verts[i].pz * 2000))}; };
        for (size_t i = 0; i < verts.size(); ++i) at[key(i)].push_back(uint32_t(i));
        const double crease = std::cos(40.0 * kPi / 180.0);
        for (size_t i = 0; i < verts.size(); ++i) {
            dvec3 sum;
            for (uint32_t j : at[key(i)])
                if (dot(flat_[j], flat_[i]) > crease) sum += flat_[j] * area_[j];
            const dvec3 n = normalize(sum);
            verts[i].nx = float(n.x); verts[i].ny = float(n.y); verts[i].nz = float(n.z);
        }
    }
    std::vector<ShipVertex> verts;

private:
    std::vector<dvec3> flat_;
    std::vector<double> area_;
};

// The main hull's cross-sections: {z, y of the middle, half width at the top, at the bottom, half height}.
constexpr double kHull[][5] = {{-23.4, -0.32, 0.75, 1.20, 0.30}, {-23.0, -0.30, 1.00, 1.50, 0.42}, {-21.5, -0.12, 1.70, 2.30, 0.80}, {-18.0, 0.15, 2.40, 3.20, 1.15},
                               {-12.0, 0.45, 2.90, 3.90, 1.45}, {-5.0, 0.60, 3.20, 4.20, 1.60},   {8.0, 0.60, 3.20, 4.20, 1.60},    {13.0, 0.60, 3.00, 4.00, 1.60}};
// The hull's section at any z, between the ones of the table.
std::array<double, 4> hullAt(double z) {
    const int n = int(sizeof(kHull) / sizeof(kHull[0]));
    int i = 0;
    while (i + 2 < n && z > kHull[i + 1][0]) ++i;
    const double t = clampd((z - kHull[i][0]) / (kHull[i + 1][0] - kHull[i][0]), 0.0, 1.0);
    return {lerp(kHull[i][1], kHull[i + 1][1], t), lerp(kHull[i][2], kHull[i + 1][2], t), lerp(kHull[i][3], kHull[i + 1][3], t), lerp(kHull[i][4], kHull[i + 1][4], t)};
}
double deckY(double z) { const auto h = hullAt(z); return h[0] + h[3]; }
// A frame lying on the hull's sloping flank: x points out of the hull, y up the slope, z aft.
Frame flank(double side, double z, double y) {
    const auto h = hullAt(z);
    const double t = clampd((y - (h[0] - h[3])) / (2 * h[3]), 0.0, 1.0);
    const dvec3 up = normalize(dvec3(side * (h[1] - h[2]), 2 * h[3], 0));
    Frame f;
    f.o = {side * lerp(h[2], h[1], t), y, z};
    f.ay = up;
    f.az = {0, 0, 1};
    f.ax = normalize(dvec3(side * up.y, -side * up.x, 0));
    return f;
}

// The engines: {x, y, z of the mouth, radius of the mouth}. Two main ones aft, one behind each hangar pod.
constexpr double kEngines[4][4] = {{-2.35, 0.80, 19.4, 1.55}, {2.35, 0.80, 19.4, 1.55}, {-7.1, 0.50, 9.6, 1.05}, {7.1, 0.50, 9.6, 1.05}};

// Builds the opaque ship, the pilot's cockpit last, then the engine plumes; `cockpitStart` and `plumeStart`
// receive the index of the first vertex of each.
//
// A patrol cruiser of our own design, in the manner of a warship more than of an aircraft: a long
// slab-sided hull with a chisel bow and a flat deck, a deckhouse forward, a hangar pod with an open,
// lit bay on each flank, a bridge tower aft with a turning radar and the pilot's glazed cockpit at
// its front, an engine block with two large bells, gun turrets, and six landing legs. About 43 m
// long, 19 m across and 8 m high.
std::vector<ShipVertex> buildShip(size_t& cockpitStart, size_t& plumeStart) {
    MeshBuilder m;
    Rng rng(0x53484950ull);
    const Frame ship;
    const Paint hull(kDeck, kPaint, kBelly);

    // Main hull.
    {
        std::vector<Ring> rings;
        for (const auto& s : kHull) rings.push_back(trapeze(s[0], s[1], s[2], s[3], s[4], std::min(0.22, s[4] * 0.5)));
        m.loft(rings, hull, ship, kHullPart, true, false);
    }
    // Engine block, wider than the hull, and its two bells.
    m.loft({trapeze(13.0, 0.62, 3.05, 4.05, 1.62, 0.2), trapeze(13.7, 0.75, 4.4, 5.2, 1.75, 0.25), trapeze(17.4, 0.75, 4.4, 5.2, 1.75, 0.25),
            trapeze(18.0, 0.75, 4.0, 4.8, 1.50, 0.25)},
           Paint(kPaintDark, kPaintDark, kBelly), ship, kHullPart, false, true);
    for (int e = 0; e < 4; ++e) {
        const double* en = kEngines[e];
        Frame f;
        f.o = {en[0], en[1], 0};
        const double r = en[3], mouth = en[2];
        // The bell, a ring round its root, and the bright bottom of the bell.
        m.tube(f, {{mouth - 2.2 * r, 0.62 * r}, {mouth - 1.4 * r, 0.66 * r}, {mouth - 0.7 * r, 0.80 * r}, {mouth - 0.2 * r, 0.95 * r}, {mouth, r}}, kDarkSteel, kMetalPart, false, false, 48);
        m.tube(f, {{mouth, r}, {mouth - 0.05, 0.93 * r}, {mouth - 0.9 * r, 0.70 * r}}, kDarkSteel, kMetalPart, false, false, 48);
        m.tube(f, {{mouth - 1.75 * r, 0.80 * r}, {mouth - 1.70 * r, 0.86 * r}, {mouth - 1.45 * r, 0.86 * r}, {mouth - 1.40 * r, 0.80 * r}}, kSteel, kMetalPart, false, false, 48);
        m.tube(f, {{mouth - 0.9 * r, 0.70 * r}, {mouth - 0.9 * r, 0.001}}, kNozzle, kNozzlePart, false, false, 48);
        // Eight stiffening ribs along the bell.
        for (int k = 0; k < 8; ++k) {
            const double a = 2 * kPi * (k + 0.5) / 8;
            Frame rib;
            rib.o = f.o + dvec3(std::cos(a), std::sin(a), 0) * (0.80 * r) + dvec3(0, 0, mouth - 0.9 * r);
            rib.ax = {std::cos(a), std::sin(a), 0};
            rib.ay = {-std::sin(a), std::cos(a), 0};
            m.box(rib, {0.10 * r, 0.035 * r, 0.55 * r}, 0.01, kSteel, kMetalPart);
        }
    }
    // Deckhouse forward.
    m.loft({trapeze(-15.6, 1.62, 0.9, 1.4, 0.25, 0.1), trapeze(-14.2, 2.05, 1.45, 1.95, 0.50, 0.15), trapeze(-7.0, 2.42, 1.70, 2.20, 0.58, 0.15),
            trapeze(-6.0, 2.36, 1.30, 1.80, 0.45, 0.12)},
           Paint(kPaintLight), ship, kHullPart, true, true);
    // Bridge tower aft: a base, the bridge with its band of windows, and the mast.
    m.loft({trapeze(3.4, 2.5, 1.3, 1.9, 0.5, 0.12), trapeze(5.0, 3.0, 2.0, 2.6, 1.0, 0.18), trapeze(11.2, 3.0, 2.0, 2.6, 1.0, 0.18), trapeze(12.4, 2.7, 1.5, 2.1, 0.7, 0.15)},
           Paint(kPaintLight), ship, kHullPart, true, true);
    m.loft({trapeze(5.0, 4.40, 0.95, 1.45, 0.42, 0.1), trapeze(5.9, 4.62, 1.50, 1.90, 0.70, 0.14), trapeze(9.2, 4.62, 1.50, 1.90, 0.70, 0.14), trapeze(10.0, 4.45, 1.15, 1.55, 0.50, 0.1)},
           Paint(kPaintLight), ship, kHullPart, true, true);
    {
        // The windows: a band of glass standing a little proud of the bridge, cut by frames.
        const double y = 4.86, hh = 0.19;
        auto halfWidth = [&](double at) { return lerp(1.90, 1.50, (at - 3.92) / 1.40) + 0.025; };
        m.loft({trapeze(5.86, y, halfWidth(y + hh) - 0.12, halfWidth(y - hh) - 0.12, hh, 0.02), trapeze(5.94, y, halfWidth(y + hh), halfWidth(y - hh), hh, 0.02),
                trapeze(9.15, y, halfWidth(y + hh), halfWidth(y - hh), hh, 0.02)},
               kGlass, ship, kGlassPart, true, false);
        for (double z = 6.3; z < 9.2; z += 0.72)
            for (double side : {-1.0, 1.0}) {
                Frame f;
                f.o = {side * (halfWidth(y) + 0.01), y, z};
                m.box(f, {0.035, hh + 0.04, 0.035}, 0.008, kPaintLight, kHullPart);
            }
        for (double x : {-1.0, -0.5, 0.0, 0.5, 1.0}) m.box({x - 0.03, y - hh - 0.04, 5.80}, {x + 0.03, y + hh + 0.04, 5.92}, 0.008, kPaintLight, kHullPart);
    }
    m.tube(Frame{{kDishX, 5.3, kDishZ}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0.0, 0.22}, {0.25, 0.14}, {1.25, 0.10}, {1.30, 0.16}, {1.38, 0.16}}, kSteel, kMetalPart, false, true, 24);
    {
        // The radar: a curved slab on a yoke, which the shader turns about the mast.
        const dvec3 hub(kDishX, 6.95, kDishZ);
        m.box({kDishX - 0.06, 6.68, kDishZ - 0.06}, {kDishX + 0.06, 6.98, kDishZ + 0.06}, 0.01, kSteel, kDishPart);
        const int slices = 20;
        for (int i = 0; i < slices; ++i) {
            const double a0 = -0.6 + 1.2 * i / slices, a1 = -0.6 + 1.2 * (i + 1) / slices;
            auto arc = [&](double a, double radius, double y) { return hub + dvec3(std::sin(a) * 2.0, y, -std::cos(a) * radius + 1.85); };
            // Front and back faces, then the edges.
            m.quad(arc(a0, 2.0, -0.32), arc(a1, 2.0, -0.32), arc(a1, 2.0, 0.42), arc(a0, 2.0, 0.42), kPaintLight, hub + dvec3(0, 0, 3), kDishPart);
            m.quad(arc(a0, 1.93, -0.32), arc(a1, 1.93, -0.32), arc(a1, 1.93, 0.42), arc(a0, 1.93, 0.42), kPaintDark, hub + dvec3(0, 0, -3), kDishPart);
            m.quad(arc(a0, 2.0, 0.42), arc(a1, 2.0, 0.42), arc(a1, 1.93, 0.42), arc(a0, 1.93, 0.42), kPaintDark, hub, kDishPart);
            m.quad(arc(a0, 2.0, -0.32), arc(a1, 2.0, -0.32), arc(a1, 1.93, -0.32), arc(a0, 1.93, -0.32), kPaintDark, hub, kDishPart);
        }
    }
    // Aerials on the tower and the deckhouse.
    for (const dvec3& foot : {dvec3(-1.2, 5.3, 9.3), dvec3(1.2, 5.3, 9.3), dvec3(0.0, 5.3, 6.1), dvec3(-1.3, 2.95, -8.0), dvec3(1.3, 2.95, -8.0)})
        m.tube(Frame{foot, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0.0, 0.035}, {0.9, 0.022}, {2.2 + 0.6 * rng.uniform(), 0.008}}, kSteel, kMetalPart, false, true, 12);

    // Hangar pods on both flanks: an open bay forward, an engine aft, held to the hull by two necks.
    for (double side : {-1.0, 1.0}) {
        Frame pod;
        pod.o = {side * 7.1, 0.5, 0};
        const Paint podPaint(kDeck, kPaint, kBelly);
        m.loft({rectangle(-8.6, 0, 0, 2.3, 1.5, 0.22), rectangle(7.0, 0, 0, 2.3, 1.5, 0.22), rectangle(8.3, 0, 0, 1.55, 1.15, 0.2)}, podPaint, pod, kHullPart, false, true);
        // The lip of the bay, striped, then the bay itself: walls, floor, and its far wall.
        m.loft({rectangle(-8.6, 0, 0, 2.3, 1.5, 0.22), rectangle(-8.72, 0, 0, 2.22, 1.42, 0.2), rectangle(-8.72, 0, 0, 1.98, 1.18, 0.1), rectangle(-8.6, 0, 0, 1.96, 1.16, 0.1)},
               kPaint, pod, kStripePart, false, false);
        m.loft({rectangle(-8.6, 0, 0, 1.96, 1.16, 0.1), rectangle(-2.6, 0, 0, 1.96, 1.16, 0.1)}, kTrench, pod, kBayPart, false, true, true);
        // A small craft parked in the bay, and crates.
        Frame craft = pod;
        craft.o = pod.o + dvec3(-0.4 * side, -0.72, -5.4);
        m.loft({rectangle(-1.5, 0, 0, 0.25, 0.14, 0.08), rectangle(-0.9, 0, 0, 0.62, 0.36, 0.14), rectangle(1.0, 0, 0, 0.66, 0.38, 0.14), rectangle(1.5, 0, 0, 0.45, 0.28, 0.1)},
               kPaintLight, craft, kHullPart, true, true);
        for (int k = 0; k < 4; ++k) {
            const dvec3 at = pod.o + dvec3(side * (1.1 + 0.4 * (k & 1)), -0.95, -4.2 + 0.55 * k);
            m.box(at - dvec3(0.22, 0.2, 0.22), at + dvec3(0.22, 0.2, 0.22), 0.02, k & 1 ? kPaintDark : kPaint, kHullPart);
        }
        // Necks, with a pipe run along each.
        for (double z : {-3.2, 3.6}) {
            m.box({side * 3.6, -0.35, z - 1.5}, {side * 5.0, 1.45, z + 1.5}, 0.14, Paint(kDeck, kPaintDark, kBelly), kHullPart);
            m.tube(Frame{{side * 3.7, 1.52, z - 0.8}, {0, 0, 1}, {0, 1, 0}, {side, 0, 0}}, {{0.0, 0.07}, {1.2, 0.07}}, kSteel, kMetalPart, false, false, 16);
            m.tube(Frame{{side * 3.7, 1.52, z + 0.8}, {0, 0, 1}, {0, 1, 0}, {side, 0, 0}}, {{0.0, 0.05}, {1.2, 0.05}}, kSteel, kMetalPart, false, false, 16);
        }
        // Position lights at the pod's outer edge: red to port, green to starboard.
        m.box({side * 9.38, 0.35, -2.2}, {side * 9.48, 0.65, -1.8}, 0.03, side < 0 ? kRed : kGreen, kLightPart);
        // Armour plates and hatches standing a little proud of the pod's top and outer side.
        for (int k = 0; k < 5; ++k) {
            const double z = -6.8 + 2.9 * k;
            m.box({side * 7.1 - 1.7, 1.98, z - 1.1}, {side * 7.1 + 1.7, 2.06, z + 1.1}, 0.03, Paint(k % 2 ? kDeck : kPaint), kHullPart);
            m.box({side * 9.38, -0.4, z - 1.15}, {side * 9.46, 1.4, z + 1.15}, 0.03, Paint(k % 2 ? kPaintDark : kPaint), kHullPart);
        }
    }

    // Gun turrets: a round base, a housing and two barrels.
    auto turret = [&](const dvec3& at, double scale) {
        m.tube(Frame{at, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{-0.05, 0.62 * scale}, {0.10 * scale, 0.62 * scale}, {0.16 * scale, 0.52 * scale}}, kPaintDark, kHullPart, false, true, 28);
        Frame body;
        body.o = at + dvec3(0, 0.34 * scale, 0.05 * scale);
        m.loft({rectangle(-0.62 * scale, 0, -0.04 * scale, 0.26 * scale, 0.12 * scale, 0.04 * scale), rectangle(-0.25 * scale, 0, 0, 0.42 * scale, 0.19 * scale, 0.06 * scale),
                rectangle(0.45 * scale, 0, 0, 0.42 * scale, 0.19 * scale, 0.06 * scale), rectangle(0.60 * scale, 0, 0, 0.32 * scale, 0.14 * scale, 0.05 * scale)},
               kPaint, body, kHullPart, true, true);
        for (double x : {-0.17, 0.17}) {
            Frame barrel;
            barrel.o = body.o + dvec3(x * scale, 0.0, -0.55 * scale);
            barrel.az = {0, 0, -1};
            barrel.ax = {-1, 0, 0};
            m.tube(barrel, {{0.0, 0.075 * scale}, {0.5 * scale, 0.075 * scale}, {0.52 * scale, 0.05 * scale}, {1.6 * scale, 0.05 * scale}, {1.62 * scale, 0.065 * scale}, {1.8 * scale, 0.065 * scale}},
                   kDarkSteel, kMetalPart, false, true, 16);
        }
    };
    turret({0.0, deckY(-18.2) - 0.02, -18.2}, 0.9);
    for (double side : {-1.0, 1.0}) {
        turret({side * 7.1, 2.06, -1.0}, 0.85);
        turret({side * 3.2, 2.50, 15.6}, 1.0);
    }

    // The deck: a trench of machinery between the deckhouse and the tower, plates, hatches, pipes.
    m.box({-1.25, 2.12, -5.6}, {1.25, 2.26, 3.0}, 0.03, kTrench, kHullPart);
    for (int k = 0; k < 46; ++k) {
        const double x = rng.range(-1.1, 1.1), z = rng.range(-5.4, 2.8), w = rng.range(0.10, 0.38), d = rng.range(0.12, 0.5), h = rng.range(0.06, 0.34);
        m.box({x - w, 2.24, z - d}, {x + w, 2.26 + h, z + d}, 0.02, Paint(rng.uniform() < 0.5 ? kPaintDark : kTrench), rng.uniform() < 0.25 ? kMetalPart : kHullPart);
    }
    for (double x : {-0.95, -0.55, 0.7}) m.tube(Frame{{x, 2.34, -5.5}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {{0.0, 0.06}, {8.4, 0.06}}, kSteel, kMetalPart, true, true, 16);
    // Plates along both sides of the deck and on the engine block.
    for (double side : {-1.0, 1.0}) {
        for (int k = 0; k < 9; ++k) {
            const double z = -11.0 + 2.3 * k + (k > 3 ? 0.6 : 0.0);
            if (z > 2.6 && z < 12.6) continue;        // the tower stands there
            m.box({side * 1.75, deckY(z) - 0.02, z - 0.95}, {side * 2.75, deckY(z) + 0.05, z + 0.95}, 0.025, Paint(k % 3 == 0 ? kPaint : kDeck), kHullPart);
        }
        for (int k = 0; k < 3; ++k) m.box({side * 1.2, 2.48, 13.9 + 1.25 * k}, {side * 4.1, 2.58, 14.9 + 1.25 * k}, 0.03, Paint(k == 1 ? kPaint : kPaintDark), kHullPart);
        // Radiator fins on the engine block's flanks.
        for (int k = 0; k < 12; ++k) m.box({side * 5.0, 0.0 + 0.0, 14.0 + 0.27 * k}, {side * 5.28, 1.7, 14.08 + 0.27 * k}, 0.01, kDarkSteel, kMetalPart);
    }
    m.box({-0.9, 2.48, 13.9}, {0.9, 2.7, 17.2}, 0.05, kTrench, kHullPart);
    for (int k = 0; k < 14; ++k) {
        const double x = rng.range(-0.75, 0.75), z = rng.range(14.1, 17.0), w = rng.range(0.08, 0.3), d = rng.range(0.1, 0.4), h = rng.range(0.05, 0.25);
        m.box({x - w, 2.68, z - d}, {x + w, 2.72 + h, z + d}, 0.02, kPaintDark, rng.uniform() < 0.3 ? kMetalPart : kHullPart);
    }

    // Flanks: ribs, raised armour panels and two rows of lit portholes.
    for (double side : {-1.0, 1.0}) {
        for (int k = 0; k < 15; ++k) {
            const double z = -19.0 + 2.2 * k;
            const auto h = hullAt(z);
            Frame f = flank(side, z, h[0] + 0.1);
            m.box(f, {0.035, h[3] * 0.80, 0.07}, 0.015, kPaintDark, kHullPart);
            if (k < 14 && !(z > -7.5 && z < 6.0)) {
                Frame g = flank(side, z + 1.1, h[0] - 0.45 * h[3]);
                m.box(g, {0.03, h[3] * 0.33, 0.85}, 0.02, Paint(k % 2 ? kPaint : kPaintDark), kHullPart);
            }
        }
        for (int row = 0; row < 2; ++row)
            for (double z = -17.0; z < 12.5; z += 0.9) {
                if (z > -7.6 && z < 6.2 && row == 0) continue;      // the pods' necks are there
                const auto h = hullAt(z);
                Frame f = flank(side, z, h[0] + (row == 0 ? 0.30 : 0.72) * h[3]);
                m.box(f, {0.02, 0.055, 0.12}, 0.012, kWindow, kWindowPart);
                m.box(f, {0.012, 0.08, 0.145}, 0.01, kDarkSteel, kMetalPart);
            }
    }
    // Windows of the deckhouse and of the tower's base.
    for (double side : {-1.0, 1.0}) {
        for (double z = -13.4; z < -7.2; z += 0.8) m.box({side * 2.0 - 0.02, 2.36, z - 0.22}, {side * 2.0 + 0.02, 2.56, z + 0.22}, 0.01, kWindow, kWindowPart);
        for (double z = 5.6; z < 11.0; z += 0.85) m.box({side * 2.34 - 0.02, 3.05, z - 0.24}, {side * 2.34 + 0.02, 3.27, z + 0.24}, 0.01, kWindow, kWindowPart);
    }
    // White strobes on the tower and under the bow.
    m.box({-0.12, 5.30, 9.5}, {0.12, 5.50, 9.74}, 0.03, kWhite, kLightPart);
    m.box({-0.12, -1.04, -10.2}, {0.12, -0.96, -9.9}, 0.02, kWhite, kLightPart);

    // Landing gear: six legs, each a strut in a sleeve, a brace and a pad.
    for (const dvec3& foot : {dvec3(-2.6, -1.75, -15.5), dvec3(2.6, -1.75, -15.5), dvec3(-7.1, -1.75, 2.0), dvec3(7.1, -1.75, 2.0), dvec3(-3.0, -1.75, 14.6), dvec3(3.0, -1.75, 14.6)}) {
        const Frame up{foot, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}};
        m.tube(up, {{0.10, 0.09}, {0.55, 0.09}, {0.56, 0.14}, {1.20, 0.14}}, kSteel, kGearPart, false, false, 20);
        m.box(foot + dvec3(-0.06, 0.45, -0.85), foot + dvec3(0.06, 0.57, 0.0), 0.02, kSteel, kGearPart);
        m.box(foot + dvec3(-0.55, 0.0, -0.75), foot + dvec3(0.55, 0.12, 0.75), 0.04, kDarkSteel, kGearPart);
    }
    // Boarding ramp under the hull, hinged at its front edge, with a rail on each side.
    m.box({-1.1, kRampY - 0.04, kRampZ}, {1.1, kRampY + 0.03, kRampZ + 3.6}, 0.02, kSteel, kRampPart);
    for (double x : {-1.06, 1.06}) m.box({x - 0.04, kRampY + 0.03, kRampZ + 0.1}, {x + 0.04, kRampY + 0.10, kRampZ + 3.5}, 0.015, kDarkSteel, kRampPart);

    // The pilot's cockpit: a glazed nose on the bridge, over the foot of the tower, with the same panes
    // and bars as its inside (render/cockpit_renderer.cpp). It comes last, to be left out when the ship
    // is seen from the pilot's seat.
    cockpitStart = m.verts.size();
    {
        const double ey = kCockpitEyeY, ez = kCockpitEyeZ;
        const Paint paint(kPaintLight, kPaint, kBelly);
        m.loft({trapeze(ez - 1.80, ey - 0.80, 0.97, 0.80, 0.38, 0.08), trapeze(ez - 0.55, ey - 0.80, 1.34, 1.15, 0.38, 0.10), trapeze(ez + 1.20, ey - 0.80, 1.34, 1.15, 0.38, 0.10)},
               paint, ship, kHullPart, true, false);
        m.loft({trapeze(ez - 1.77, ey - 0.40, 0.93, 0.95, 0.02, 0.0), trapeze(ez - 1.25, ey + 0.12, 0.42, 1.09, 0.54, 0.03), trapeze(ez - 0.40, ey + 0.12, 0.66, 1.29, 0.54, 0.03),
                trapeze(ez + 0.55, ey + 0.12, 0.66, 1.29, 0.54, 0.03)},
               kGlass, ship, kGlassPart, false, false);
        m.loft({trapeze(ez + 0.55, ey + 0.12, 0.67, 1.30, 0.54, 0.03), trapeze(ez + 1.20, ey + 0.06, 0.67, 1.30, 0.48, 0.03)}, paint, ship, kHullPart, false, false);
        m.box({-0.72, ey + 0.63, ez - 0.44}, {0.72, ey + 0.70, ez + 0.62}, 0.02, kPaintLight, kHullPart);
        // A foot under its overhang, in the deck's trench.
        m.loft({trapeze(ez - 1.55, 2.95, 0.40, 0.55, 0.80, 0.08), trapeze(ez - 0.70, 2.95, 0.50, 0.70, 0.80, 0.08)}, Paint(kPaintDark), ship, kHullPart, true, true);
        auto bar = [&](const dvec3& a, const dvec3& b) {
            Frame f;
            f.o = (a + b) * 0.5 + dvec3(0, ey, ez);
            f.az = normalize(b - a);
            f.ax = normalize(cross(std::fabs(f.az.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(0, 0, 1), f.az));
            f.ay = cross(f.az, f.ax);
            m.box(f, {0.05, 0.05, 0.5 * length(b - a) + 0.03}, 0.015, kPaintLight, kHullPart);
        };
        for (double s : {-1.0, 1.0}) {
            const dvec3 footA(s * 0.95, -0.42, -1.75), headA(s * 0.42, 0.64, -1.25), footB(s * 1.30, -0.42, -0.55), headB(s * 0.668, 0.64, -0.40), footC(s * 1.30, -0.42, 0.55),
                headC(s * 0.668, 0.64, 0.55);
            bar(footA, headA); bar(footB, headB); bar(footC, headC);
            bar(footA, footB); bar(footB, footC); bar(headA, headB); bar(headB, headC);
        }
        bar({-0.95, -0.42, -1.75}, {0.95, -0.42, -1.75});
        bar({-0.42, 0.64, -1.25}, {0.42, 0.64, -1.25});
        bar({-0.668, 0.64, -0.40}, {0.668, 0.64, -0.40});
        bar({0, 0.64, -1.25}, {0, 0.64, -0.40});
    }

    m.smooth();

    // Engine plumes: thin cones that the shader stretches with the thrust.
    plumeStart = m.verts.size();
    for (const auto& e : kEngines) {
        const dvec3 at(e[0], e[1], 0);
        const int seg = 24;
        const double r = e[3] * 0.72, len = kPlumeLength * e[3] / 1.55;
        for (int i = 0; i < seg; ++i) {
            const double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            const dvec3 corners[3] = {at + dvec3(r * std::cos(a0), r * std::sin(a0), e[2] - 0.3), at + dvec3(r * std::cos(a1), r * std::sin(a1), e[2] - 0.3), at + dvec3(0, 0, e[2] + len)};
            for (const dvec3& p : corners)
                m.verts.push_back({float(p.x), float(p.y), float(p.z), float(e[2] - 0.3), float(len + 0.3), 0.0f, kNozzle.r, kNozzle.g, kNozzle.b, kPlumePart});
        }
    }
    return m.verts;
}

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aPart;
uniform mat4 uViewProj;
uniform mat3 uShip;        // ship frame -> world axes
uniform vec3 uPosition;    // km, relative to the camera
uniform float uPlume, uGear, uRamp, uSpin;
out vec3 vNormal; out vec3 vRel; out vec3 vCol; out vec3 vModel; out vec3 vModelN; out float vPart; out float vAlong;
void main() {
    vec3 p = aPos, n = aNormal;
    vAlong = 0.0;
    if (aPart > 1.5 && aPart < 2.5) {                                             // plume length follows the thrust
        vAlong = (p.z - aNormal.x) / aNormal.y;
        p.z = aNormal.x + (p.z - aNormal.x) * uPlume;
        n = vec3(0.0, 1.0, 0.0);
    }
    if (aPart > 2.5 && aPart < 3.5) p.y = mix(0.3, p.y, uGear);                   // gear folds into the belly
    if (aPart > 4.5 && aPart < 5.5) {                                             // the radar turns about its mast
        float c = cos(uSpin), s = sin(uSpin);
        vec2 d = p.xz - vec2(0.0, 7.5);
        p.xz = vec2(0.0, 7.5) + vec2(d.x * c + d.y * s, -d.x * s + d.y * c);
        n.xz = vec2(n.x * c + n.z * s, -n.x * s + n.z * c);
    }
    if (aPart > 5.5 && aPart < 6.5) {                                             // the ramp swings down to the ground
        float a = uRamp * 0.21, c = cos(a), s = sin(a);
        vec2 d = vec2(p.z + 3.0, p.y + 1.0);
        p.z = -3.0 + d.x * c + d.y * s;
        p.y = -1.0 - d.x * s + d.y * c;
        n.zy = vec2(n.z * c + n.y * s, -n.z * s + n.y * c);
    }
    vModel = p;
    vModelN = n;
    vRel = uShip * (p * 0.001) + uPosition;
    vNormal = uShip * n;
    vCol = aCol;
    vPart = aPart;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kFsHead = R"(#version 450 core
in vec3 vNormal; in vec3 vRel; in vec3 vCol; in vec3 vModel; in vec3 vModelN; in float vPart; in float vAlong;
uniform mat3 uShip;
uniform vec3 uSunDir, uSunColor, uEngine, uVelDir, uSkyUp, uSkyAbove, uSkyBelow;
uniform float uGear, uTime, uHeat, uThrust;
uniform sampler2DArray uAlbedo, uNormalMap;
uniform vec3 uSiteOrigin;      // km, relative to the camera
uniform mat3 uSiteAxes;        // columns: east, up, north
out vec4 oCol;
)";
const char* kFsBody = R"(
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1, 0)), f.x), mix(hash21(i + vec2(0, 1)), hash21(i + vec2(1, 1)), f.x), f.y);
}
// A material laid on the model along its three axes: colour (height in alpha) and the bump of its
// normal map, in the model's axes.
void material(float layer, vec3 p, vec3 w, out vec4 colour, out vec3 bump) {
    colour = texture(uAlbedo, vec3(p.zy, layer)) * w.x + texture(uAlbedo, vec3(p.zx, layer)) * w.y + texture(uAlbedo, vec3(p.xy, layer)) * w.z;
    vec2 tx = texture(uNormalMap, vec3(p.zy, layer)).xy * 2.0 - 1.0;
    vec2 ty = texture(uNormalMap, vec3(p.zx, layer)).xy * 2.0 - 1.0;
    vec2 tz = texture(uNormalMap, vec3(p.xy, layer)).xy * 2.0 - 1.0;
    bump = w.x * vec3(0.0, tx.y, tx.x) + w.y * vec3(ty.y, 0.0, ty.x) + w.z * vec3(tz.x, tz.y, 0.0);
}
void main() {
    if (vPart > 2.5 && vPart < 3.5 && uGear < 0.02) discard;
    if (vPart > 1.5 && vPart < 2.5) {
        // Plume: a hot core fading to nothing at the tip, with standing shock diamonds and a flicker (additive).
        float along = clamp(vAlong, 0.0, 1.0);
        float diamonds = 0.75 + 0.35 * sin(along * 38.0 - uTime * 9.0) * (1.0 - along);
        float flicker = 0.9 + 0.1 * sin(uTime * 47.0 + vModel.x * 3.0) * sin(uTime * 31.0);
        oCol = vec4(uEngine * 0.5 * pow(1.0 - along, 2.2) * diamonds * flicker, 1.0);
        return;
    }
    vec3 nModel = normalize(vModelN);
    vec3 view = normalize(-vRel);
    vec3 w = pow(abs(nModel), vec3(6.0));
    w /= w.x + w.y + w.z;
    float dist = length(vRel) * 1000.0;                    // metres

    vec3 albedo = vCol, glow = vec3(0.0), bump = vec3(0.0);
    float metal = 0.0, rough = 0.5, ao = 1.0;
    bool plated = vPart < 0.5 || (vPart > 5.5 && vPart < 6.5) || vPart > 9.5;
    bool steel = (vPart > 7.5 && vPart < 8.5) || (vPart > 2.5 && vPart < 3.5);
    if (plated) {
        // Painted plating at two sizes, so that no repetition shows from far, with grime on top.
        vec4 fine, broad; vec3 fineBump, broadBump;
        material(0.0, vModel / 10.0, w, fine, fineBump);
        material(0.0, vModel.zxy / 31.0 + 0.37, w.zxy, broad, broadBump);
        broadBump = broadBump.yzx;
        float far = smoothstep(25.0, 140.0, dist);
        vec3 paint = mix(fine.rgb, fine.rgb * 0.5 + broad.rgb * 0.5, 0.35 + 0.5 * far) / 0.34;
        // Whole sections of the hull were painted at different times.
        paint *= 0.95 + 0.10 * hash21(floor(vec2(vModel.z / 4.3 + 0.3, vModel.y / 1.9 + step(0.0, vModel.x))));
        float grime = vnoise(vModel.zy * vec2(0.22, 1.4) + vModel.x) * 0.6 + vnoise(vModel.zx * vec2(0.9, 2.3)) * 0.4;
        albedo = 0.40 * vCol * paint * (0.86 + 0.20 * grime);
        // Soot behind the engines and round the gun muzzles, rain streaks down the flanks.
        albedo *= 1.0 - 0.45 * smoothstep(15.0, 18.2, vModel.z) * (0.4 + 0.6 * vnoise(vModel.xy * 1.7));
        albedo *= 1.0 - 0.14 * (1.0 - abs(nModel.y)) * vnoise(vec2(vModel.z * 3.1 + vModel.x, vModel.y * 0.35));
        bump = mix(fineBump, broadBump, 0.25 + 0.5 * far) * (1.6 - far);
        rough = clamp(0.62 - 0.35 * (fine.a - 0.5) - 0.18 * grime, 0.28, 0.85);
        metal = 0.25 * smoothstep(0.26, 0.14, dot(fine.rgb, vec3(0.333)));        // chipped paint shows the steel
        ao = 0.55 + 0.45 * smoothstep(0.25, 0.55, fine.a);
        if (vPart > 9.5 && vPart < 10.5) {
            // Inside a hangar bay: strip lights along the ceiling and the walls, a lit far wall.
            float strip = smoothstep(0.42, 0.46, abs(fract(vModel.z * 0.9) - 0.5)) * step(0.3, abs(nModel.y) + abs(nModel.x));
            float end = step(0.5, abs(nModel.z));
            glow = vec3(1.0, 0.86, 0.62) * (0.7 * strip + 0.05 * end + 0.02);
            albedo *= 0.8;
        }
        if (vPart > 10.5) {
            // The lip of a bay: slanted black and yellow stripes.
            float stripe = step(0.5, fract((vModel.x + vModel.y) * 1.6));
            albedo = mix(vec3(0.02), vec3(0.62, 0.42, 0.02), stripe) * (0.6 + 0.5 * grime);
            rough = 0.6;
        }
    } else if (steel) {
        // Bare metal: brushed cladding, darker in its hollows.
        vec4 tex; vec3 texBump;
        material(6.0, vModel / 2.2, w, tex, texBump);
        albedo = vCol * tex.rgb / 0.42 * (0.8 + 0.3 * vnoise(vModel.zy * 5.0));
        bump = texBump * 0.6;
        metal = 1.0;
        rough = 0.34 + 0.2 * vnoise(vModel.xz * 9.0 + vModel.y * 4.0);
        ao = 0.6 + 0.4 * tex.a * 2.0;
    }
    bool glass = vPart > 3.5 && vPart < 4.5;
    if (glass) { albedo = vCol; rough = 0.06; metal = 0.0; }
    if (vPart > 4.5 && vPart < 5.5) { albedo = 0.30 * vCol; rough = 0.45; metal = 0.3; }

    vec3 n = normalize(vNormal + uShip * (bump - nModel * dot(bump, nModel)) * 0.9);
    // The sun, the light of the surroundings (sky above, ground below, or the faint glow of space),
    // and a little light from behind so that the hull never vanishes against black space.
    // Over a city the towers may stand between the hull and the sun.
    vec3 sunLight = uSunColor * cityShadow(transpose(uSiteAxes) * (vRel - uSiteOrigin) * 1000.0 + transpose(uSiteAxes) * n * 0.15);
    vec3 col = pbrLight(albedo, metal, rough, n, view, uSunDir, sunLight);
    col += pbrAmbient(albedo, metal, rough, n, view, ao, uSkyUp, uSkyAbove, uSkyBelow);
    col += albedo * (0.03 + 0.07 * max(dot(n, -uSunDir), 0.0)) * ao;
    if (glass) {
        // Glass: the sky mirrored, more at a glancing angle, and the dim light of the room behind.
        float fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(n, view), 0.0), 5.0);
        col = pbrSky(reflect(-view, n), uSkyUp, uSkyAbove, uSkyBelow, 0.05) * fresnel + pbrLight(vec3(0.0), 0.0, 0.06, n, view, uSunDir, sunLight);
        col += vec3(0.30, 0.55, 0.70) * 0.10 * (1.0 - fresnel) + vec3(0.03, 0.05, 0.08) * (1.0 - fresnel);
    }
    if (vPart > 8.5 && vPart < 9.5) {
        // Portholes: most are lit, each with its own warmth; a few are dark glass.
        vec2 id = floor(vec2(vModel.z / 0.45, vModel.y * 2.0 + sign(vModel.x)));
        float on = step(0.42, hash21(id));
        col = mix(vec3(0.01, 0.015, 0.02) + pbrSky(reflect(-view, n), uSkyUp, uSkyAbove, uSkyBelow, 0.1) * 0.3,
                  vCol * (0.45 + 0.5 * hash21(id + 3.0)), on);
    }
    col += glow;
    // The engines light the stern and what stands behind them.
    col += albedo * uEngine * 0.12 * smoothstep(9.0, 19.0, vModel.z) * max(nModel.z, 0.0);
    // Air friction: the faces that meet the air glow orange, then white.
    float facing = max(dot(n, uVelDir), 0.0);
    float heat = uHeat * (0.25 + 0.75 * facing * facing) * (0.75 + 0.25 * vnoise(vModel.zy * 3.0 + uTime * 6.0));
    col += vec3(2.6, 0.9, 0.25) * heat + vec3(1.5, 1.4, 1.2) * max(heat - 0.6, 0.0);
    if (vPart > 0.5 && vPart < 1.5) {
        // The bottom of an engine bell: a bright core, flickering, with a darker rim of injectors.
        float r = fract(sin(dot(floor(vModel.xy * 6.0), vec2(12.9, 78.2))) * 43758.5);
        col = uEngine * (0.85 + 0.15 * sin(uTime * 40.0 + r * 6.28));
    }
    if (vPart > 6.5 && vPart < 7.5) {
        // Position lights: red and green breathe, white strobes flash twice every second and a half.
        bool white = vCol.g > 0.9 && vCol.r > 0.9;
        float t = fract(uTime / 1.5);
        float on = white ? step(t, 0.06) + step(0.16, t) * step(t, 0.22) : 0.55 + 0.45 * sin(uTime * 3.0);
        col = vCol * (0.08 + 3.0 * on);
    }
    col = 1.0 - exp(-col * 1.15);
    oCol = vec4(pow(col, vec3(1.0 / 2.2)), 1.0);
})";

}  // namespace

ShipRenderer::ShipRenderer() {
    const std::string fs = std::string(kFsHead) + kSunShadowGlsl + kCityShadowGlsl + kPbrGlsl + kFsBody;
    program_ = makeProgram("ship", kVs, fs.c_str());
    size_t cockpitStart = 0, plumeStart = 0;
    std::vector<ShipVertex> verts = buildShip(cockpitStart, plumeStart);
    vertexCount_ = GLsizei(verts.size());
    cockpitStart_ = GLsizei(cockpitStart);
    plumeStart_ = GLsizei(plumeStart);
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(ShipVertex)), verts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, px)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, nx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, r)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, part)));
    glBindVertexArray(0);
}

ShipRenderer::~ShipRenderer() {
    glDeleteBuffers(1, &vbo_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
}

void ShipRenderer::draw(const ShipView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(program_);
    setMat4(program_, "uViewProj", view.viewProj);
    // Ship frame axes in world space: x = right, y = up, -z = forward.
    const Basis& b = view.ship;
    float m[9] = {float(b.right.x), float(b.right.y), float(b.right.z), float(b.up.x), float(b.up.y), float(b.up.z),
                  float(-b.fwd.x),  float(-b.fwd.y),  float(-b.fwd.z)};
    glUniformMatrix3fv(glGetUniformLocation(program_, "uShip"), 1, GL_FALSE, m);
    setVec3(program_, "uPosition", view.positionKm);
    setVec3(program_, "uSunDir", view.sunDir);
    glUniform3f(glGetUniformLocation(program_, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
    const double t = 0.06 + 0.94 * view.thrust;
    if (view.hyperspace) glUniform3f(glGetUniformLocation(program_, "uEngine"), 3.0f, 3.5f, 5.0f);
    else glUniform3f(glGetUniformLocation(program_, "uEngine"), float(0.5 * t), float(1.1 * t), float(2.6 * t));
    setFloat(program_, "uPlume", view.hyperspace ? 1.6 : 0.08 + 0.92 * view.thrust);
    setFloat(program_, "uGear", view.gear);
    setFloat(program_, "uRamp", view.ramp);
    setFloat(program_, "uTime", std::fmod(view.time, 3600.0));
    setFloat(program_, "uSpin", std::fmod(view.time * 0.9, 2.0 * kPi));
    setFloat(program_, "uHeat", view.heat);
    setFloat(program_, "uThrust", view.hyperspace ? 1.0 : view.thrust);
    setVec3(program_, "uVelDir", view.velDir);
    setVec3(program_, "uSkyUp", view.skyUp);
    glUniform3f(glGetUniformLocation(program_, "uSkyAbove"), view.skyAbove[0], view.skyAbove[1], view.skyAbove[2]);
    glUniform3f(glGetUniformLocation(program_, "uSkyBelow"), view.skyBelow[0], view.skyBelow[1], view.skyBelow[2]);
    // The city's shadows, when there is one under the ship.
    const float axes[9] = {float(view.siteEast.x), float(view.siteEast.y), float(view.siteEast.z), float(view.siteUp.x),    float(view.siteUp.y),
                           float(view.siteUp.z),   float(view.siteNorth.x), float(view.siteNorth.y), float(view.siteNorth.z)};
    glUniformMatrix3fv(glGetUniformLocation(program_, "uSiteAxes"), 1, GL_FALSE, axes);
    setVec3(program_, "uSiteOrigin", view.siteOriginKm);
    bindSunShadows(program_, view.siteOriginKm, view.siteEast, view.siteUp, view.siteNorth);
    setVec3(program_, "uSunSite", dvec3(dot(view.sunDir, view.siteEast), dot(view.sunDir, view.siteUp), dot(view.sunDir, view.siteNorth)));
    // Without a city the map is not read, and the sun always reaches the hull.
    setFloat(program_, "uCityMap", view.cityHeightTex ? 1.0 : 0.0);
    if (!view.cityHeightTex) setVec3(program_, "uSunSite", dvec3(0, 1, 0));
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, view.cityHeightTex);
    setInt(program_, "uCityHeight", 5);
    const GroundTextures& built = builtTextures();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, built.normal);
    setInt(program_, "uNormalMap", 1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, built.albedo);
    setInt(program_, "uAlbedo", 0);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, view.cockpitOpen ? cockpitStart_ : plumeStart_);
    // The plumes are light, not matter: added on top, without hiding anything.
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, plumeStart_, vertexCount_ - plumeStart_);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
