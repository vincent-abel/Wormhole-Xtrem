#include "render/ship_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "core/paths.h"
#include "render/gl_util.h"
#include "render/site_common.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"

namespace wx {

namespace {

// Part of the ship a vertex belongs to; the shader treats each differently.
constexpr float kHullPart = 0.0f, kNozzlePart = 1.0f, kBellPart = 2.0f, kGearPart = 3.0f, kGlassPart = 4.0f, kDishPart = 5.0f,
                kRampPart = 6.0f, kLightPart = 7.0f, kMetalPart = 8.0f, kDarkPart = 9.0f, kTilePart = 10.0f, kAccentPart = 11.0f, kLensPart = 12.0f;
// What a painted part is, for its livery (fourth of a vertex's extra numbers).
constexpr float kBodyZone = 0.0f, kPlainZone = 1.0f, kFinZone = 2.0f, kHousingZone = 3.0f, kWingZone = 4.0f, kArmourZone = 5.0f;
// How a lamp shines (first of its extra numbers).
constexpr float kSteadyLamp = 0.0f, kStrobeLamp = 1.0f, kBeaconLamp = 2.0f, kLandingLamp = 3.0f, kEngineLamp = 4.0f;

struct ShipVertex {
    float px, py, pz;     // metres, ship frame: x right, y up, bow towards -z
    float nx, ny, nz;
    float r, g, b;        // tint of the paint, or the colour itself for glass and lights
    float part;
    float extra[4];       // where the vertex is on its body, for the livery; or how the part moves
};
using Extra = std::array<float, 4>;

struct Color {
    float r, g, b;
};
constexpr Color kPaint{1.00f, 1.00f, 1.00f}, kPaintDark{0.36f, 0.38f, 0.41f}, kTile{0.50f, 0.50f, 0.52f}, kGlass{0.02f, 0.035f, 0.05f},
    kSteel{0.56f, 0.57f, 0.59f}, kChrome{0.86f, 0.87f, 0.88f}, kDarkSteel{0.22f, 0.22f, 0.24f}, kNozzle{0.55f, 0.75f, 1.0f},
    kGunmetalTint{0.17f, 0.18f, 0.19f}, kAmber{1.0f, 0.45f, 0.05f}, kRed{1.0f, 0.06f, 0.04f}, kGreen{0.04f, 1.0f, 0.22f}, kWhite{1.0f, 1.0f, 1.0f}, kAccent{0.86f, 0.24f, 0.03f};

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

class MeshBuilder {
public:
    // The extra numbers given to the vertices made from now on: the same for all, or found from where
    // each one is.
    Extra extra{0.0f, 0.0f, 0.0f, kPlainZone};
    std::function<Extra(const dvec3&)> extraAt;

    // A flat triangle whose normal is the one its corners give, turning anticlockwise seen from outside.
    void face(const dvec3& a, const dvec3& b, const dvec3& c, Color color, float part) {
        const dvec3 cr = cross(b - a, c - a);
        const double area = 0.5 * length(cr);
        if (area < 1e-10) return;
        const dvec3 n = cr / (2.0 * area);
        for (const dvec3& p : {a, b, c}) {
            const Extra e = extraAt ? extraAt(p) : extra;
            verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), color.r, color.g, color.b, part, {e[0], e[1], e[2], e[3]}});
            flat_.push_back(n);
            area_.push_back(area);
        }
    }
    // A flat triangle whose normal points the way of `towards`.
    void faceTowards(const dvec3& a, const dvec3& b, const dvec3& c, Color color, float part, const dvec3& towards) {
        if (dot(cross(b - a, c - a), towards) < 0) face(a, c, b, color, part);
        else face(a, b, c, color, part);
    }
    // A flat triangle whose normal points away from `inside` (or towards it).
    void tri(const dvec3& a, const dvec3& b, const dvec3& c, Color color, const dvec3& inside, float part, bool inward = false) {
        const dvec3 cr = cross(b - a, c - a);
        if ((dot(cr, (a + b + c) / 3.0 - inside) < 0) != inward) face(a, c, b, color, part);
        else face(a, b, c, color, part);
    }
    void quad(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, Color color, const dvec3& inside, float part, bool inward = false) {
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
        const int segments = anyRadius ? corners : 0;
        std::vector<std::vector<dvec3>> points;
        for (const Ring& ring : rings) {
            std::vector<dvec3> row;
            for (const Point& p : rounded(ring, segments)) row.push_back(frame.at(p[0], p[1], ring.z));
            points.push_back(std::move(row));
        }
        sweep(points, paint, part, capFirst, capLast, inward);
    }
    // The same through rings given point by point, each with as many points, in the same order.
    void sweep(const std::vector<std::vector<dvec3>>& points, const Paint& paint, float part, bool capFirst, bool capLast, bool inward = false) {
        std::vector<dvec3> centres;
        for (const auto& row : points) {
            dvec3 centre;
            for (const dvec3& p : row) centre += p;
            centres.push_back(centre / double(row.size()));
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
    // A body turned about the frame's z axis: its profile is given as {z, radius} points, with the
    // outside on the left of someone who walks along it (so a profile that goes back towards smaller z
    // is the inside of a hollow body, and one that runs towards the axis is a face that looks along z).
    void revolve(const Frame& frame, const std::vector<Point>& profile, Color color, float part, int sides = 36) {
        for (size_t s = 0; s + 1 < profile.size(); ++s) {
            const double z0 = profile[s][0], r0 = profile[s][1], z1 = profile[s + 1][0], r1 = profile[s + 1][1];
            if (std::fabs(z1 - z0) < 1e-9 && std::fabs(r1 - r0) < 1e-9) continue;
            for (int i = 0; i < sides; ++i) {
                const double a0 = 2 * kPi * i / sides, a1 = 2 * kPi * (i + 1) / sides, am = 0.5 * (a0 + a1);
                const dvec3 out = (frame.ax * std::cos(am) + frame.ay * std::sin(am)) * (z1 - z0) - frame.az * (r1 - r0);
                const dvec3 a = frame.at(r0 * std::cos(a0), r0 * std::sin(a0), z0), b = frame.at(r0 * std::cos(a1), r0 * std::sin(a1), z0);
                const dvec3 c = frame.at(r1 * std::cos(a1), r1 * std::sin(a1), z1), d = frame.at(r1 * std::cos(a0), r1 * std::sin(a0), z1);
                faceTowards(a, b, c, color, part, out);
                faceTowards(a, c, d, color, part, out);
            }
        }
    }
    // A straight rod between two points, closed at both ends.
    void rod(const dvec3& from, const dvec3& to, double radius, Color color, float part, int sides = 10) {
        Frame f;
        f.o = from;
        f.az = normalize(to - from);
        f.ax = normalize(cross(std::fabs(f.az.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), f.az));
        f.ay = cross(f.az, f.ax);
        const double l = length(to - from);
        revolve(f, {{0.0, 0.0}, {0.0, radius}, {l, radius}, {l, 0.0}}, color, part, sides);
    }
    // Turns the faces made since vertex `from` that look down more than `below` into thermal tiles.
    void underside(size_t from, double below) {
        for (size_t i = from; i + 2 < verts.size(); i += 3)
            if (flat_[i].y < below)
                for (size_t k = i; k < i + 3; ++k) {
                    verts[k].part = kTilePart;
                    verts[k].r = kTile.r; verts[k].g = kTile.g; verts[k].b = kTile.b;
                }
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
    int corners = 5;      // segments in a rounded corner of a ring

private:
    std::vector<dvec3> flat_;
    std::vector<double> area_;
};

// A smooth curve through points given in order, which never overshoots them.
class Curve {
public:
    Curve(std::vector<Point> points) : p_(std::move(points)), m_(p_.size(), 0.0) {
        const size_t n = p_.size();
        std::vector<double> d(n - 1);
        for (size_t i = 0; i + 1 < n; ++i) d[i] = (p_[i + 1][1] - p_[i][1]) / (p_[i + 1][0] - p_[i][0]);
        m_[0] = d[0];
        m_[n - 1] = d[n - 2];
        for (size_t i = 1; i + 1 < n; ++i) {
            if (d[i - 1] * d[i] <= 0) continue;
            const double h0 = p_[i][0] - p_[i - 1][0], h1 = p_[i + 1][0] - p_[i][0], w1 = 2 * h1 + h0, w2 = h1 + 2 * h0;
            m_[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i]);
        }
    }
    double operator()(double x) const {
        const size_t n = p_.size();
        if (x <= p_[0][0]) return p_[0][1];
        if (x >= p_[n - 1][0]) return p_[n - 1][1];
        size_t i = 0;
        while (i + 2 < n && x > p_[i + 1][0]) ++i;
        const double h = p_[i + 1][0] - p_[i][0], t = (x - p_[i][0]) / h, t2 = t * t, t3 = t2 * t;
        return (2 * t3 - 3 * t2 + 1) * p_[i][1] + (t3 - 2 * t2 + t) * h * m_[i] + (-2 * t3 + 3 * t2) * p_[i + 1][1] + (t3 - t2) * h * m_[i + 1];
    }

private:
    std::vector<Point> p_;
    std::vector<double> m_;
};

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
// around the main engines (kMainNozzle in render/ship_renderer.h). {z, half width, half height, chamfer}.
constexpr double kHousingX = kMainNozzleX, kHousingY = kMainNozzleY;
// Aft, the housing runs on round the nozzle, which stands back in it.
constexpr double kHousing[][4] = {{1.00, 0.42, 0.38, 0.15}, {1.35, 0.88, 0.83, 0.31}, {1.90, 1.22, 1.16, 0.43}, {2.80, 1.45, 1.40, 0.50},
                                  {4.00, 1.50, 1.45, 0.52}, {16.60, 1.50, 1.45, 0.52}, {17.90, 1.47, 1.42, 0.52}, {18.55, 1.43, 1.38, 0.50}};
constexpr double kHousingZ0 = 1.00, kHousingZ1 = 18.55, kHousingTop = kHousingY + 1.45, kHousingBottom = kHousingY - 1.45;
constexpr double kShroudR = 1.17;      // the round opening in the housing's end, where the nozzle is

// ---- What stands on the hull ----

// The engines: {x, y, z of the mouth, radius of the mouth}. Two main ones in the housings, a smaller
// one in the tail between them.
constexpr double kEngines[3][4] = {{-kMainNozzleX, kMainNozzleY, kMainNozzleZ, kMainNozzleR}, {kMainNozzleX, kMainNozzleY, kMainNozzleZ, kMainNozzleR},
                                   {0.0, kMainNozzleY, kMainNozzleZ, 0.62}};
// The canopy over the pilot (kCockpitEye in render/ship_renderer.h): a bubble of glass round the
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
constexpr double kGroundY = -1.75;                // where the ground is under a landed ship
Point stairHinge() {
    const double z = 0.5 * (kDoorZ0 + kDoorZ1);
    return {bodyAt(z).half + strakeAt(z) - 0.02, bodyAt(z).chine + 0.02};
}

// A light that glows round itself, drawn over the hull as a soft disc.
struct Lamp {
    float x, y, z;
    float r, g, b;
    float size;           // metres
    float mode, phase;
};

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

// A landing leg under `top`: a sleeve and its piston, braces, the links that keep the foot straight,
// a wide foot, and the two doors of its bay. It swings up about its top, forwards or aft.
void buildLeg(MeshBuilder& m, const dvec3& top, double swing, bool fine) {
    m.extraAt = nullptr;
    m.extra = {float(top.y), float(top.z), float(swing), 0.0f};
    const Frame down{top, {1, 0, 0}, {0, 0, -1}, {0, -1, 0}};
    const double length = top.y - kGroundY, knee = 0.52 * length;
    const int sides = fine ? 20 : 8;
    m.revolve(down, {{-0.05, 0.0}, {-0.05, 0.27}, {0.12, 0.27}, {0.16, 0.225}, {knee, 0.225}, {knee + 0.03, 0.26}, {knee + 0.12, 0.26}, {knee + 0.15, 0.16}}, kSteel, kGearPart, sides);
    m.revolve(down, {{knee, 0.145}, {length - 0.2, 0.145}}, kChrome, kGearPart, sides);
    // The foot: an axle across, and a pad with a raised middle.
    const dvec3 foot(top.x, kGroundY, top.z);
    m.rod(foot + dvec3(-0.40, 0.27, 0), foot + dvec3(0.40, 0.27, 0), 0.17, kSteel, kGearPart, fine ? 14 : 6);
    m.box(foot + dvec3(-0.78, 0.0, -0.98), foot + dvec3(0.78, 0.12, 0.98), 0.05, kDarkSteel, kGearPart);
    m.box(foot + dvec3(-0.52, 0.12, -0.66), foot + dvec3(0.52, 0.19, 0.66), 0.03, kDarkSteel, kGearPart);
    // Braces: one along the ship, two across.
    m.rod(top + dvec3(0, -0.02, swing * 1.45), top + dvec3(0, -knee + 0.05, swing * 0.20), 0.085, kSteel, kGearPart, 8);
    for (double side : {-1.0, 1.0}) m.rod(top + dvec3(side * 0.74, -0.02, 0), top + dvec3(side * 0.20, -knee + 0.08, 0), 0.065, kSteel, kGearPart, 8);
    if (fine) {
        const dvec3 a = top + dvec3(0, -knee - 0.06, -swing * 0.25), k = top + dvec3(0, -0.72 * length, -swing * 0.56), b = foot + dvec3(0, 0.38, -swing * 0.15);
        for (double side : {-1.0, 1.0}) {
            m.rod(a + dvec3(side * 0.09, 0, 0), k + dvec3(side * 0.09, 0, 0), 0.04, kSteel, kGearPart, 6);
            m.rod(k + dvec3(side * 0.09, 0, 0), b + dvec3(side * 0.09, 0, 0), 0.04, kSteel, kGearPart, 6);
        }
        m.rod(k + dvec3(-0.14, 0, 0), k + dvec3(0.14, 0, 0), 0.05, kChrome, kGearPart, 6);
        m.rod(top + dvec3(0.24, -0.1, swing * 0.05), top + dvec3(0.24, -knee, swing * 0.05), 0.022, kDarkSteel, kGearPart, 6);
    }
    // The doors of the bay hang open on either side from their hinges, leaning out: a thick skin, and
    // on its inner face a frame round the edge, ribs across it, the hinges' knuckles and brackets
    // along the top, and the jack that opens it.
    constexpr double kLean = 0.45, kHalfHeight = 0.37, kHalfLength = 0.72, kSkin = 0.03;
    const int corners = m.corners;
    m.corners = 1;
    for (double side : {-1.0, 1.0}) {
        const dvec3 hinge = top + dvec3(side * 0.60, 0.02, 0);
        const dvec3 out(side * std::cos(kLean), std::sin(kLean), 0), hang(side * std::sin(kLean), -std::cos(kLean), 0), along(0, 0, 1);
        // A box on the door: `across` metres down from the hinge, `off` metres out of the skin's middle (negative: inwards).
        auto onDoor = [&](double across, double off, double z, const dvec3& half, double bevel, Color c) {
            m.box(Frame{hinge + hang * across + out * off + along * z, out, hang, along}, half, bevel, c, kGearPart);
        };
        onDoor(0.04 + kHalfHeight, 0.0, 0.0, {kSkin, kHalfHeight, kHalfLength}, 0.02, kDarkSteel);
        if (!fine) continue;
        const double inner = -kSkin - 0.028;
        onDoor(0.07, inner, 0.0, {0.028, 0.03, kHalfLength - 0.03}, 0.008, kSteel);
        onDoor(0.04 + 2 * kHalfHeight - 0.04, inner, 0.0, {0.028, 0.03, kHalfLength - 0.03}, 0.008, kSteel);
        for (double z : {-1.0, 1.0}) onDoor(0.04 + kHalfHeight, inner, z * (kHalfLength - 0.05), {0.028, kHalfHeight - 0.03, 0.025}, 0.008, kSteel);
        for (double z : {-0.36, 0.0, 0.36}) onDoor(0.04 + kHalfHeight, -kSkin - 0.02, z, {0.02, kHalfHeight - 0.06, 0.014}, 0.006, kSteel);
        onDoor(0.04 + kHalfHeight, -kSkin - 0.016, 0.0, {0.016, 0.016, kHalfLength - 0.06}, 0.005, kSteel);
        for (double z : {-0.52, 0.0, 0.52}) {
            m.rod(hinge + along * (z - 0.07), hinge + along * (z + 0.07), 0.034, kChrome, kGearPart, 8);
            onDoor(0.07, -kSkin - 0.02, z, {0.02, 0.06, 0.045}, 0.006, kSteel);
            m.box(Frame{hinge + dvec3(-side * 0.03, 0.05, z), {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}, {0.05, 0.05, 0.045}, 0.0, kDarkSteel, kGearPart);
        }
        // The jack: a sleeve from the top of the bay to a cylinder rod on the door's middle.
        const dvec3 base = top + dvec3(side * 0.30, -0.02, 0.0), end = hinge + hang * 0.42 - out * (kSkin + 0.05);
        const dvec3 mid = base + (end - base) * 0.55;
        m.rod(base, mid, 0.038, kSteel, kGearPart, 10);
        m.rod(mid - (end - base) * 0.05, end, 0.020, kChrome, kGearPart, 8);
    }
    m.corners = corners;
}

// A block of three small thrusters that steer the ship in space. `f`: x out of the hull, z along the block.
void buildThrusters(MeshBuilder& m, const Frame& f) {
    m.box(Frame{f.o + f.ax * 0.012, f.az, f.ay, f.ax}, {0.36, 0.15, 0.025}, 0.012, kPaintDark, kDarkPart);
    for (int k = -1; k <= 1; ++k) {
        const Frame cup{f.o + f.az * (0.21 * k) + f.ax * 0.02, f.ay, f.az, f.ax};
        m.revolve(cup, {{0.0, 0.080}, {0.05, 0.088}, {0.05, 0.066}, {0.012, 0.04}, {0.012, 0.0}}, kDarkSteel, kDarkPart, 12);
    }
}

// The whole ship. `fine` builds everything; otherwise a lighter mesh without the small parts, for a
// ship seen from far and for the shadow it throws. `lamps` receives the lights that glow.
std::vector<ShipVertex> buildShip(bool fine, std::vector<Lamp>* lamps, size_t* canopyStart = nullptr) {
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

// ---- Shaders ----

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aPart;
layout(location=4) in vec4 aExtra;
uniform mat4 uViewProj;
uniform mat3 uShip;        // ship frame -> world axes
uniform vec3 uPosition;    // km, relative to the camera
uniform float uGear, uRamp, uSpin;
uniform vec4 uStairs;      // the hinge of the stairs (x, y), their slope when down, the turn that folds them
uniform vec3 uMoves;       // the sensor's axis (x, z), and how much the folded stairs shorten
out vec3 vNormal; out vec3 vRel; out vec3 vCol; out vec3 vModel; out vec3 vModelN; out float vPart; out vec4 vExtra;
void main() {
    vec3 p = aPos, n = aNormal;
    if (aPart > 2.5 && aPart < 3.5) {                                             // a leg swings up about its top
        float a = (1.0 - uGear) * 1.75 * aExtra.z, c = cos(a), s = sin(a);
        vec2 d = vec2(p.z - aExtra.y, p.y - aExtra.x);
        p.z = aExtra.y + d.x * c - d.y * s;
        p.y = aExtra.x + d.x * s + d.y * c;
        n.zy = vec2(n.z * c - n.y * s, n.z * s + n.y * c);
    }
    if (aPart > 4.5 && aPart < 5.5) {                                             // the sensor turns about its mast
        float c = cos(uSpin), s = sin(uSpin);
        vec2 d = p.xz - uMoves.xy;
        p.xz = uMoves.xy + vec2(d.x * c + d.y * s, -d.x * s + d.y * c);
        n.xz = vec2(n.x * c + n.z * s, -n.x * s + n.z * c);
    }
    if (aPart > 5.5 && aPart < 6.5) {                                             // the stairs turn up into the hull and shorten
        vec2 dir = vec2(cos(uStairs.z), -sin(uStairs.z)), across = vec2(-dir.y, dir.x);
        vec2 d = p.xy - uStairs.xy;
        float along = dot(d, dir) * mix(uMoves.z, 1.0, uRamp), off = dot(d, across);
        float a = (1.0 - uRamp) * uStairs.w, c = cos(a), s = sin(a);
        vec2 dir2 = vec2(dir.x * c - dir.y * s, dir.x * s + dir.y * c);
        p.xy = uStairs.xy + dir2 * along + vec2(-dir2.y, dir2.x) * off;
        n.xy = vec2(n.x * c - n.y * s, n.x * s + n.y * c);
    }
    vModel = p;
    vModelN = n;
    vRel = uShip * (p * 0.001) + uPosition;
    vNormal = uShip * n;
    vCol = aCol;
    vPart = aPart;
    vExtra = aExtra;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
// For the sun's shadow maps: only where the ship is.
const char* kDepthFs = R"(#version 450 core
in float vPart;
uniform float uGear, uRamp;
void main() {
    if ((vPart > 2.5 && vPart < 3.5 && uGear < 0.02) || (vPart > 5.5 && vPart < 6.5 && uRamp < 0.02)) discard;
})";
const char* kFsHead = R"(
in vec3 vNormal; in vec3 vRel; in vec3 vCol; in vec3 vModel; in vec3 vModelN; in float vPart; in vec4 vExtra;
uniform mat3 uShip;
uniform vec3 uSunDir, uSunColor, uEngine, uVelDir, uSkyUp, uSkyAbove, uSkyBelow;
uniform float uGear, uRamp, uTime, uHeat, uThrust;
uniform float uOverPicture;    // 1: drawn over the finished picture, tone-mapped here; 0: into the HDR picture
uniform sampler2DArray uAlbedo, uNormalMap;
uniform sampler2D uMarks;      // the hull's number, as the distance to its strokes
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
// 0 below the edge, 1 above, one pixel wide.
float above(float edge, float x) {
    float w = fwidth(x) * 0.7 + 1e-6;
    return smoothstep(edge - w, edge + w, x);
}
float between(float a, float b, float x) { return above(a, x) * (1.0 - above(b, x)); }
// A line of the given half width (metres) where d (metres) is zero, which thins out when it is far.
float stroke(float d, float halfWidth) {
    float w = fwidth(d) + 1e-6;
    return (1.0 - smoothstep(halfWidth, halfWidth + w, abs(d))) * clamp(4.0 * halfWidth / w, 0.0, 1.0);
}
// Plates laid in courses along p.x, each course shifted against its neighbours: the distance to the
// nearest joint (metres) and a number of the plate's own.
vec2 plates(vec2 p, vec2 size) {
    float row = floor(p.y / size.y);
    float x = p.x / size.x + hash21(vec2(row, 7.3));
    float dx = (0.5 - abs(fract(x) - 0.5)) * size.x, dy = (0.5 - abs(fract(p.y / size.y) - 0.5)) * size.y;
    return vec2(min(dx, dy), hash21(vec2(floor(x), row) + 17.0));
}
// Panels of many sizes: a grid of cells of the given size, each split two or three times at random
// places, across its longer side. The distance to the nearest joint (metres), a number of the panel's
// own, and the distance from the fastener nearest its corners.
vec3 panels(vec2 p, vec2 size) {
    vec2 cell = floor(p / size), f = p - cell * size, lo = vec2(0.0), hi = size;
    for (int k = 0; k < 3; ++k) {
        vec2 span = hi - lo;
        if (k == 2 && hash21(cell + lo * 1.7 + 41.0) < 0.4) break;
        float t = mix(0.28, 0.72, hash21(cell + lo * 3.1 + hi * 0.7 + float(k) * 13.7));
        if (span.x > span.y * mix(0.6, 1.4, hash21(cell + float(k) * 5.3))) {
            float cut = lo.x + span.x * t;
            if (f.x < cut) hi.x = cut; else lo.x = cut;
        } else {
            float cut = lo.y + span.y * t;
            if (f.y < cut) hi.y = cut; else lo.y = cut;
        }
    }
    vec2 inner = min(f - lo, hi - f);
    return vec3(min(inner.x, inner.y), hash21(cell * 7.1 + lo * 2.3 + hi * 1.1), length(inner - 0.075));
}
// A rectangle of the given half size with round corners: negative inside, metres.
float roundBox(vec2 p, vec2 size, float r) {
    vec2 q = abs(p) - size + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}
// The hull's number written in a rectangle (uv from 0 to 1): 1 on a stroke.
float number(vec2 uv) {
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return 0.0;
    float d = textureLod(uMarks, uv, 0.0).r;
    float w = fwidth(d) * 0.8 + 1e-4;
    return smoothstep(0.5 - w, 0.5 + w, d);
}
// How far (metres, across the glass at q) the line from the eyes to q passes from the strut between
// a and b, all from the eyes.
float strut(vec3 q, vec3 a, vec3 b) {
    vec3 n = normalize(cross(a, b));
    if (dot(cross(a, q), n) >= 0.0 && dot(cross(q, b), n) >= 0.0) return abs(dot(q, n));
    return min(length(cross(q, normalize(a))), length(cross(q, normalize(b))));
}
const vec3 kWhitePaint = vec3(0.70, 0.71, 0.72), kAccentPaint = vec3(0.74, 0.17, 0.02), kGraphite = vec3(0.060, 0.064, 0.072);
const vec3 kGunmetal = vec3(0.115, 0.122, 0.134);
// Yellow and black stripes on the slant, 0.2 m wide, along x.
vec3 hazard(float x) {
    float s = fract(x / 0.4), w = fwidth(x / 0.4) + 1e-4;
    return mix(vec3(0.62, 0.42, 0.02), vec3(0.025), smoothstep(0.5 - w, 0.5 + w, s) * (1.0 - smoothstep(1.0 - w, 1.0, s)) + (1.0 - smoothstep(0.0, w, s)));
}

void main() {
    bool gear = vPart > 2.5 && vPart < 3.5, stairs = vPart > 5.5 && vPart < 6.5;
    if ((gear && uGear < 0.02) || (stairs && uRamp < 0.02)) discard;
    vec3 P = vModel, nModel = normalize(vModelN), gn = normalize(vNormal);
    vec3 view = normalize(-vRel);
    vec3 w = pow(abs(nModel), vec3(6.0));
    w /= w.x + w.y + w.z;
    float dist = length(vRel) * 1000.0;                    // metres
    float near = 1.0 - smoothstep(40.0, 220.0, dist);      // small relief fades with the distance
    // How the skin bends here, per metre: positive on an edge that stands out, negative in a hollow.
    vec3 dpx = dFdx(vRel) * 1000.0, dpy = dFdy(vRel) * 1000.0;
    float bend = (dot(dFdx(gn), dpx) + dot(dFdy(gn), dpy)) / max(dot(dpx, dpx) + dot(dpy, dpy), 1e-9);

    bool hull = vPart < 0.5, glass = vPart > 3.5 && vPart < 4.5, dish = vPart > 4.5 && vPart < 5.5, accent = vPart > 10.5 && vPart < 11.5;
    bool lens = vPart > 11.5;
    bool tiles = vPart > 9.5 && vPart < 10.5, bell = vPart > 1.5 && vPart < 2.5, inside = vPart > 0.5 && vPart < 1.5;
    bool bare = (vPart > 7.5 && vPart < 8.5) || gear || stairs, darkPart = vPart > 8.5 && vPart < 9.5;
    bool lamp = (vPart > 6.5 && vPart < 7.5) || (gear && vExtra.w > 0.5);

    vec3 albedo = vCol, glow = vec3(0.0), bump = vec3(0.0);
    float metal = 0.0, rough = 0.5, ao = 1.0, relief = 0.0, coat = 0.0, pane = 0.0, lit = 0.0, doorway = 0.0;
    float grime = vnoise(P.zy * vec2(0.22, 1.4) + P.x) * 0.6 + vnoise(P.zx * vec2(0.9, 2.3)) * 0.4;
    float chips = vnoise(P.zy * 9.0 + P.x * 5.0) * 0.6 + vnoise(P.xz * 23.0 + P.y * 11.0) * 0.4;
    float edge = smoothstep(2.5, 9.0, bend);
    if (hull || glass || dish || accent) {
        // Painted plating: the livery first, then the joints of the plates, the wear and the dirt.
        float zone = glass || dish || accent ? 1.0 : vExtra.w;
        vec3 paint = kWhitePaint;
        float sheen = 0.36;                    // roughness of the paint
        vec2 joint;                            // distance to the nearest joint, number of the plate
        float rivet = 1.0;                     // distance from the nearest fastener
        float lines = 0.0;                     // other joints: doors, hatches, moving surfaces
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
        if (accent) paint = kAccentPaint;
        if (glass) {
            // The canopy: glass, and its frames where the eyes see the cockpit's struts
            // (canopy:: in render/ship_renderer.h): three pillars on either side, the sills, the bars
            // over and under the windscreen, the roof's bars and the solid roof aft.
            vec3 q = P - vec3(0.0, COCKPIT_EYE_Y, COCKPIT_EYE_Z);
            vec3 side = vec3(q.x < 0.0 ? -1.0 : 1.0, 1.0, 1.0), flip = vec3(-1.0, 1.0, 1.0);
            vec3 fA = FOOT_A * side, hA = HEAD_A * side, fB = FOOT_B * side, hB = HEAD_B * side, fC = FOOT_C * side, hC = HEAD_C * side;
            float d = min(strut(q, fA, hA), min(strut(q, fB, hB), strut(q, fC, hC)));
            d = min(d, min(strut(q, fA, fB), strut(q, fB, fC)));
            d = min(d, min(strut(q, hA, hB), strut(q, hB, hC)));
            d = min(d, min(strut(q, FOOT_A * flip, FOOT_A), strut(q, HEAD_A * flip, HEAD_A)));
            d = min(d, min(strut(q, HEAD_B * flip, HEAD_B), strut(q, HEAD_A * vec3(0.0, 1.0, 1.0), HEAD_B * vec3(0.0, 1.0, 1.0))));
            // Aft of the roof's panes the room has a ceiling: seen from the eyes, the glass over it is solid.
            vec3 onRoof = q * (HEAD_B.y / max(q.y, 1e-3));
            float roof = step(0.05, q.y) * above(HEAD_B.z, onRoof.z) * (1.0 - above(HEAD_B.x, abs(onRoof.x)));
            roof = max(roof, above(HEAD_C.z, q.z));        // and aft of the last pillars, walls
            float frame = max(1.0 - above(0.05, d), roof);
            pane = 1.0 - frame;
            paint = kGraphite * 1.8;
            joint = vec2(1.0, 0.5);
            lines = stroke(d - 0.05, 0.008) * (1.0 - roof);
            relief += 0.012 * (1.0 - smoothstep(0.03, 0.055, d));
        }
        // Each plate has its own shade and its own gloss; the joints are fine dark grooves.
        float groove = stroke(joint.x, 0.007) * (glass ? 0.0 : 1.0);
        float cut = max(groove * 0.6, lines);
        // Fasteners at the corners of some panels; a few panels are newer, or older, than the rest.
        float fastener = (1.0 - smoothstep(0.010, 0.016, rivet)) * step(0.45, fract(joint.y * 7.3)) * near;
        float shade = 0.93 + 0.10 * joint.y - 0.07 * step(0.92, joint.y) + 0.05 * step(joint.y, 0.06);
        albedo = paint * shade * (1.0 - 0.72 * cut) * (1.0 - 0.35 * fastener);
        relief -= 0.0022 * max(1.0 - smoothstep(0.0, 0.02, joint.x), lines);
        relief += 0.0015 * fastener;
        sheen += (joint.y - 0.5) * 0.14;
        // Fine plating and its grain from the generated material, lightly.
        vec4 fine; vec3 fineBump;
        material(0.0, P / 6.0, w, fine, fineBump);
        albedo *= mix(1.0, dot(fine.rgb, vec3(0.333)) / 0.34, 0.16);
        bump = fineBump * 0.35 * near;
        // Dirt: streaks down the flanks, soot aft and behind the nacelles' nozzles.
        float streak = vnoise(vec2(P.z * 3.1 + P.x, P.y * 0.35));
        albedo *= 1.0 - 0.16 * (1.0 - abs(nModel.y)) * streak;
        albedo *= 0.90 + 0.14 * grime;
        float soot = smoothstep(14.6, 17.0, P.z) * (0.45 + 0.55 * vnoise(P.xy * 1.7));
        albedo *= 1.0 - 0.55 * soot;
        // Paint gone from the edges that stand out and along some joints: the metal shows.
        float worn = max(edge * smoothstep(0.50, 0.70, chips), (1.0 - smoothstep(0.0, 0.04, joint.x)) * smoothstep(0.72, 0.82, chips)) * near;
        albedo = mix(albedo, vec3(0.46, 0.47, 0.49), worn);
        metal = worn;
        rough = clamp(mix(sheen + 0.22 * grime * grime + 0.3 * soot, 0.30, worn), 0.16, 0.95);
        coat = (1.0 - worn) * (1.0 - soot) * (1.0 - 0.6 * cut) * smoothstep(0.8, 0.45, sheen);
        ao = 1.0 - 0.45 * smoothstep(0.3, 3.0, -bend);
    } else if (tiles) {
        // Thermal tiles underneath: small dark squares, a few of them newer, under long streaks.
        vec2 q = abs(nModel.y) > 0.5 ? P.xz : (abs(nModel.x) > 0.5 ? P.yz : P.xy);
        q /= 0.34;
        q.x += 0.5 * mod(floor(q.y), 2.0);
        vec2 f = fract(q);
        float gap = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 0.34, id = hash21(floor(q));
        albedo = vec3(0.040, 0.042, 0.047) * (0.75 + 0.6 * id);
        if (id > 0.965) albedo = vec3(0.11, 0.11, 0.115);
        albedo *= 1.0 - 0.55 * stroke(gap, 0.004) * near;
        albedo *= 0.75 + 0.5 * vnoise(vec2(P.x * 2.2, P.z * 0.22));
        vec2 panel = plates(vec2(P.z, P.x), vec2(3.6, 1.9));
        albedo = mix(albedo, vec3(0.10), 0.5 * stroke(panel.x, 0.009));
        relief -= 0.002 * (1.0 - smoothstep(0.0, 0.012, gap));
        rough = 0.56 + 0.22 * id;
        float worn = edge * smoothstep(0.45, 0.7, chips) * near;
        albedo = mix(albedo, vec3(0.30, 0.30, 0.32), worn);
        metal = worn;
        ao = 0.9 - 0.4 * smoothstep(0.3, 3.0, -bend);
    } else if (bare) {
        // Bare metal: brushed, darker in its hollows; the pistons are polished.
        vec4 tex; vec3 texBump;
        material(6.0, P / 1.6, w, tex, texBump);
        albedo = vCol * mix(vec3(1.0), tex.rgb / 0.42, 0.5) * (0.85 + 0.25 * vnoise(P.zy * 5.0));
        bump = texBump * 0.4 * near;
        metal = 1.0;
        rough = vCol.g > 0.8 ? 0.14 : 0.30 + 0.2 * vnoise(P.xz * 9.0 + P.y * 4.0);
        ao = 1.0 - 0.4 * smoothstep(0.5, 6.0, -bend);
    } else if (bell) {
        // An engine bell: steel coloured by the heat, straw then blue towards the lip, with the fine
        // ribs of its cooling tubes; at full push its throat glows red.
        float along = vExtra.y;
        vec3 tint = mix(vec3(0.30, 0.22, 0.14), vec3(0.16, 0.17, 0.26), smoothstep(0.25, 0.8, along));
        tint = mix(tint, vec3(0.20, 0.20, 0.21), smoothstep(0.85, 1.0, along));
        albedo = tint * (0.8 + 0.4 * vnoise(vec2(vExtra.x * 40.0, along * 6.0)));
        relief = 0.0025 * cos(vExtra.x * 6.2832 * 72.0) * near * (1.0 - smoothstep(0.15, 0.4, fwidth(vExtra.x * 72.0)));
        metal = 1.0;
        rough = 0.34 + 0.2 * grime;
        glow = vec3(1.0, 0.22, 0.04) * 0.5 * uThrust * uThrust * smoothstep(0.75, -0.1, along) * step(0.001, uEngine.b);
    } else if (darkPart) {
        albedo = vCol * 0.16;
        metal = 0.6;
        rough = 0.6;
        ao = 0.8;    } else if (lens) {
        // The glass over a sensor: black and glossy.
        albedo = vec3(0.012, 0.016, 0.022);
        rough = 0.08;
        coat = 1.0;
    }
    if (inside) {
        // Inside a bell, cold: steel coloured by the heat it has seen, blue and bronze at the throat,
        // straw further out, plain towards the lip, ribbed by its cooling channels; the plug in the
        // throat the same, its tip straw; the copper injector plate behind it, with rings of injectors.
        float along = clamp(vExtra.y, 0.0, 1.0);
        vec3 tint = mix(vec3(0.15, 0.16, 0.30), vec3(0.34, 0.22, 0.12), smoothstep(0.0, 0.30, along));
        tint = mix(tint, vec3(0.48, 0.38, 0.20), smoothstep(0.30, 0.60, along));
        tint = mix(tint, vec3(0.42, 0.42, 0.44), smoothstep(0.70, 1.0, along));
        float channels = vExtra.x * 120.0;
        float fine = 1.0 - smoothstep(0.15, 0.4, fwidth(channels));
        albedo = tint * 0.75 * (0.80 + 0.35 * vnoise(vec2(vExtra.x * 60.0, along * 9.0))) * (1.0 - 0.30 * fine * smoothstep(0.30, 0.48, abs(fract(channels) - 0.5)));
        relief = 0.0015 * cos(channels * 6.2832) * near * fine;
        metal = 1.0;
        rough = 0.36 + 0.15 * grime;
        if (vExtra.z > 0.5 && vExtra.z < 1.5) {
            albedo = mix(vec3(0.16, 0.15, 0.24), vec3(0.50, 0.40, 0.22), smoothstep(0.25, 0.68, along)) * (0.85 + 0.3 * vnoise(vec2(vExtra.x * 30.0, along * 5.0)));
            relief = 0.0;
        } else if (vExtra.z > 1.5) {
            float rr = vExtra.y, ring = rr / 0.045, f = fract(ring) - 0.5;
            float count = max(6.0, floor(6.2832 * (floor(ring) + 0.5)));        // injectors about as far apart as the rings
            float cellA = fract(vExtra.x * count) - 0.5;
            float d = length(vec2(cellA * 6.2832 * rr / count, f * 0.045));
            float holes = (1.0 - smoothstep(0.009, 0.014, d)) * between(0.29, 0.44, rr) * near;
            albedo = vec3(0.46, 0.26, 0.16) * (0.8 + 0.3 * vnoise(vec2(vExtra.x * 40.0, rr * 30.0))) * (1.0 - 0.85 * holes);
            albedo = mix(albedo, vec3(0.14, 0.13, 0.22), smoothstep(0.30, 0.10, rr));
            relief = -0.002 * holes;
            rough = 0.42;
        }
    }
    if (pane > 0.0) {
        // Glass: dark, smooth, a mirror at a glancing angle.
        albedo = mix(albedo, vec3(0.012, 0.018, 0.024), pane);
        metal *= 1.0 - pane;
        rough = mix(rough, 0.05, pane);
        coat *= 1.0 - pane;
        relief *= 1.0 - pane;
        bump *= 1.0 - pane;
    }

    // The relief, turned into the way the skin faces.
    vec3 n = gn;
    {
        vec3 r1 = cross(dpy, gn), r2 = cross(gn, dpx);
        float det = dot(dpx, r1);
        vec3 slope = (r1 * dFdx(relief) + r2 * dFdy(relief)) / (abs(det) > 1e-10 ? det : 1e-10);
        float steep = length(slope);
        if (steep > 1.2) slope *= 1.2 / steep;
        n = normalize(gn - slope + uShip * (bump - nModel * dot(bump, nModel)) * 0.9);
    }
    // The sun, the light of the surroundings (sky above, ground below, or the faint glow of space),
    // and a little light from behind so that the hull never vanishes against black space. Over a city
    // the towers may stand between the hull and the sun. Near the ground the photographed sky is in
    // the site's axes: the directions are given in them.
    mat3 toSite = transpose(uSiteAxes);
    vec3 nSite = toSite * n, viewSite = toSite * view, upSite = toSite * uSkyUp;
    vec3 sunLight = uSunColor * cityShadow(toSite * (vRel - uSiteOrigin) * 1000.0 + nSite * 0.15);
    // Deep in a bell the sun hardly reaches past its walls.
    if (inside) sunLight *= 0.15 + 0.85 * smoothstep(0.35, 1.0, vExtra.z > 1.5 ? 0.0 : vExtra.y);
    vec3 col = pbrLight(albedo, metal, rough, n, view, uSunDir, sunLight);
    col += pbrAmbient(albedo, metal, rough, nSite, viewSite, ao, upSite, uSkyAbove, uSkyBelow);
    col += albedo * (0.03 + 0.07 * max(dot(n, -uSunDir), 0.0)) * ao;
    if (coat > 0.0) {
        // The lacquer over the paint mirrors the sky and the sun, more at a glancing angle.
        float fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(gn, view), 0.0), 5.0);
        vec3 gSite = toSite * gn;
        col += coat * fresnel * ao * pbrSky(reflect(-viewSite, gSite), upSite, uSkyAbove, uSkyBelow, 0.10);
        col += coat * pbrLight(vec3(0.0), 0.0, 0.16, gn, view, uSunDir, sunLight);
    }
    if (pane > 0.0) {
        // Behind a pane: the dim light of the cockpit, or a lit cabin.
        vec3 room = glass ? vec3(0.03, 0.06, 0.08) * (0.4 + 0.6 * smoothstep(0.5, -0.4, P.y - COCKPIT_EYE_Y)) : vec3(1.0, 0.80, 0.55) * 0.35 * lit;
        col += pane * room * (1.0 - 0.5 * pow(1.0 - max(dot(gn, view), 0.0), 3.0));
    }
    if (doorway > 0.0) {
        // The open door: the lit lock behind it.
        float up = clamp((vExtra.y - DOOR_SILL) / (DOOR_HEAD - DOOR_SILL), 0.0, 1.0);
        vec3 lock = vec3(1.0, 0.80, 0.58) * (0.035 + 0.30 * smoothstep(0.55, 1.0, up) * smoothstep(0.5, 0.2, abs(P.z - 0.5 * (DOOR_Z0 + DOOR_Z1))));
        col = mix(col, lock, doorway);
    }
    col += glow;
    // The engines light the stern and what stands behind them.
    col += albedo * uEngine * 0.10 * smoothstep(11.0, 19.0, P.z) * (0.25 + 0.75 * max(nModel.z, 0.0));
    // Air friction: the faces that meet the air glow orange, then white.
    float facing = max(dot(n, uVelDir), 0.0);
    float heat = uHeat * (0.25 + 0.75 * facing * facing) * (0.75 + 0.25 * vnoise(P.zy * 3.0 + uTime * 6.0));
    col += vec3(2.6, 0.9, 0.25) * heat + vec3(1.5, 1.4, 1.2) * max(heat - 0.6, 0.0);
    if (inside) {
        // Inside an engine bell: the gas is brightest at the throat; the wall glows with it.
        float along = clamp(vExtra.y, 0.0, 1.0);
        float flicker = 0.9 + 0.1 * sin(uTime * 41.0 + vExtra.x * 31.0) * sin(uTime * 27.0);
        // There is little light in there: what the sky sends in at the mouth, fainter deep inside.
        col += albedo * (uSkyAbove + uSkyBelow) * 0.30 * (0.35 + 0.65 * along);
        if (vExtra.z > 1.5) {
            // The injector plate: a white-blue sheet of fire.
            col += mix(uEngine, vec3(dot(uEngine, vec3(0.45))), 0.5) * 0.9 * flicker;
        } else if (vExtra.z > 0.5) {
            // The plug: white-hot at its tip, blue down its sides.
            float tip = smoothstep(0.25, 0.68, along);
            col += mix(uEngine, vec3(dot(uEngine, vec3(0.45))), 0.4 + 0.5 * tip) * (0.35 + 1.1 * tip) * flicker;
        } else {
            col += uEngine * (0.05 + 0.8 * pow(1.0 - along, 3.0)) * flicker;
            col += vec3(1.0, 0.35, 0.08) * 0.25 * uThrust * along * step(0.001, uEngine.b);
        }
    }
    if (lamp) {
        // Lights: the position lights are steady, the strobes flash twice, the beacons flash in turn,
        // the landing lights burn while the gear is down.
        float mode = gear ? 3.0 : vExtra.x, phase = gear ? 0.0 : vExtra.y, on = 1.0;
        if (mode > 0.5 && mode < 1.5) { float t = fract(uTime / 1.4); on = step(t, 0.05) + step(0.14, t) * step(t, 0.19); }
        else if (mode > 1.5 && mode < 2.5) { float t = fract(uTime / 1.2 + phase); on = smoothstep(0.0, 0.02, t) * (1.0 - smoothstep(0.07, 0.16, t)); }
        else if (mode > 2.5) on = step(0.5, uGear);
        col = vCol * (0.10 + 3.2 * on) + vec3(0.25) * pow(max(dot(n, normalize(view + uSunDir)), 0.0), 40.0);
    }
    if (uOverPicture > 0.5) col = pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2));
    oCol = vec4(col, 1.0);
})";

// The flames: each is a box of glowing gas behind a nozzle, drawn as a stack of sheets that face
// the camera, from the far side of the box to the near one. Each sheet adds the light of the gas it
// stands for, and is hidden like anything else by what is in front of it: the hull, or the ground.
const char* kFlameVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uCamRight, uCamUp, uCamFwd;
uniform vec4 uRect;        // the part of the view the box takes: tangents of its left, bottom, right and top
uniform vec3 uDepth;       // nearest and farthest sheet (metres along the view), and how many there are
out vec3 vRel;
flat out float vSheet;
void main() {
    int corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
    vSheet = float(gl_InstanceID);
    float d = mix(uDepth.x, uDepth.y, (vSheet + 0.5) / uDepth.z);
    vec2 t = mix(uRect.xy, uRect.zw, q);
    vRel = (uCamRight * t.x + uCamUp * t.y + uCamFwd) * d;
    gl_Position = uViewProj * vec4(vRel * 0.001, 1.0);
})";
const char* kFlameFs = R"(#version 450 core
in vec3 vRel;              // metres from the camera
flat in float vSheet;
uniform mat3 uShip;
uniform vec3 uPosition, uCamFwd;
uniform vec3 uDepth;
uniform vec4 uNozzle;      // the mouth (x, y, z) and its radius, metres in the ship's frame
uniform vec2 uBox;         // half the width and the length of the box, in radii
uniform float uTime, uThrust, uAir, uHyper, uPower, uSeed;
uniform float uOverPicture;    // 1: laid over the finished picture; 0: added to the HDR picture
uniform float uHalo;           // how much of the gas's own glow is drawn: less where the picture's bloom spreads it
uniform sampler3D uNoise;
out vec4 oCol;
// The light sent by the gas at q (radii: z downstream of the mouth).
vec3 gas(vec3 q) {
    float z = q.z, rho = length(q.xy), u = z / uBox.y;
    float fade = 1.0 - smoothstep(0.55, 1.0, u);
    // Billows carried downstream, faster with more push.
    float n1 = texture(uNoise, vec3(q.xy * 0.22, z * 0.09 - uTime * (1.6 + 1.6 * uThrust)) + uSeed).r;
    float n2 = texture(uNoise, vec3(q.xy * 0.60 + 0.3, z * 0.25 - uTime * (4.0 + 4.0 * uThrust)) + uSeed).r;
    float churn = (n1 - 0.5) * 1.4 + (n2 - 0.5) * 0.7;
    // The core: white-hot where it leaves the throat, blue at its edge. It swells and narrows in
    // cells, most in air; where it narrows a bright disc stands, fainter cell after cell, and where
    // it swells its edge shines as a ring. Seen from behind, the discs and rings stacked one behind
    // the other show how far the jet reaches.
    float cell = 1.25 + 0.85 * uThrust;
    float k = z / cell - 0.6, index = floor(k + 0.5), dz = (k - index) * cell;
    float order = mix(0.55, 1.0, uAir) * smoothstep(0.30, 0.85, uThrust);
    float lc = (0.9 + 3.2 * uThrust) * (1.0 + 0.6 * uAir);
    float rc = mix(0.56, 0.44, uAir) * (1.0 + 0.10 * z / (lc + 1.0)) * (1.0 + 0.16 * order * cos(6.2832 * (k + 0.5)));
    float core = exp(-2.2 * rho * rho / (rc * rc)) * exp(-pow(z / lc, 1.5)) * (1.0 - 0.55 * order * (0.5 + 0.5 * cos(6.2832 * (k + 0.5))));
    float disc = order * step(-0.5, index) * exp(-0.30 * max(index, 0.0)) * exp(-dz * dz / 0.035 - rho * rho / (0.28 * rc * rc)) * fade;
    float swell = pow(0.5 - 0.5 * cos(6.2832 * k), 2.0) * step(0.0, k);
    float edge = rho - 1.05 * rc;
    float ring = order * swell * exp(-0.40 * max(index, 0.0)) * exp(-edge * edge / (0.012 + 0.004 * z)) * fade;
    // The hot gas at the mouth itself: a bright disc filling the nozzle's exit.
    float mouth = exp(-z * z / 0.30) * exp(-rho * rho / 0.55) * smoothstep(0.0, 0.25, uThrust + uHyper);
    // Round the core, a sheath of thinner gas that churns: wide in vacuum, close to the jet in air.
    float rs = 0.72 + mix(0.30, 0.07, uAir) * z;
    float sheath = exp(-1.5 * rho * rho / (rs * rs)) / (rs * rs) * exp(-z / (0.40 * uBox.y)) * clamp(1.0 + 1.1 * churn, 0.0, 2.2) * fade;
    // A faint glow round it all, the light the gas throws into the air.
    float halo = exp(-0.5 * rho * rho / (rs * rs + 1.0)) * exp(-z / (0.25 * uBox.y)) * fade;
    vec3 white = vec3(1.0, 0.98, 0.95);
    vec3 blue = mix(vec3(0.30, 0.55, 1.0), vec3(0.62, 0.86, 1.0), uHyper);
    vec3 tail = mix(vec3(0.42, 0.20, 1.0), vec3(1.0, 0.42, 0.14), uAir);
    tail = mix(tail, vec3(0.35, 0.80, 1.0), uHyper);
    vec3 coreCol = mix(white, blue, smoothstep(0.15, 0.95, rho / rc + 0.35 * z / lc));
    vec3 sheathCol = mix(blue, tail, smoothstep(0.08, 0.6, u + 0.12 * churn));
    // Nothing reaches the walls of the box.
    float kept = (1.0 - smoothstep(0.55 * uBox.x, 0.97 * uBox.x, rho)) * (1.0 - smoothstep(0.85, 1.0, u));
    return (coreCol * core * 3.4 + vec3(1.0, 0.92, 0.78) * disc * mix(4.0, 6.0, uAir) + mix(blue, white, 0.25) * ring * 1.1 + white * mouth * 2.0 + sheathCol * sheath * 0.55 +
            sheathCol * halo * 0.04 * uHalo) * kept;
}
void main() {
    float thick = (uDepth.y - uDepth.x) / uDepth.z, depth = dot(vRel, uCamFwd);
    // Each pixel reads the gas a little before or behind its sheet, so that the sheets do not show.
    float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    vec3 at = vRel * (1.0 + (grain - 0.5) * thick / depth);
    vec3 q = (transpose(uShip) * (at - uPosition * 1000.0) - uNozzle.xyz) / uNozzle.w;
    if (abs(q.x) > uBox.x || abs(q.y) > uBox.x || q.z < 0.0 || q.z > uBox.y) discard;
    float path = thick * length(vRel) / depth / uNozzle.w;
    vec3 light = gas(q) * path * uPower;
    if (uOverPicture < 0.5) {
        // Light added to the scene's, which the tone mapping brightens where it is faint.
        oCol = vec4(light * 0.6, 1.0);
        return;
    }
    vec3 col = 1.0 - exp(-light);
    // The picture keeps 256 levels: a faint sheet is rounded up for some pixels and down for others,
    // in turn from sheet to sheet, so that their sum is right.
    col += (fract(grain + vSheet * 0.6180340) - 0.5) / 255.0;
    oCol = vec4(max(col, 0.0), 1.0);
})";

// The glow round a light: a soft disc that faces the camera, a little nearer than the light.
const char* kLampVs = R"(#version 450 core
layout(location=0) in vec3 aCentre; layout(location=1) in vec3 aColor; layout(location=2) in vec3 aHow;   // size, mode, phase
uniform mat4 uViewProj;
uniform mat3 uShip;
uniform vec3 uPosition, uEngine;
uniform float uTime, uGear, uBurn, uDay;
out vec2 vCorner; out vec3 vColor; out float vSize;
void main() {
    int corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : -1.0);
    float mode = aHow.y, on = 1.0;
    vec3 colour = aColor;
    vec3 c = uShip * (aCentre * 0.001) + uPosition;
    vec3 toEye = normalize(-c);
    if (mode > 0.5 && mode < 1.5) { float t = fract(uTime / 1.4); on = step(t, 0.05) + step(0.14, t) * step(t, 0.19); }
    else if (mode > 1.5 && mode < 2.5) { float t = fract(uTime / 1.2 + aHow.z); on = smoothstep(0.0, 0.02, t) * (1.0 - smoothstep(0.07, 0.16, t)); }
    else if (mode > 2.5 && mode < 3.5) on = step(0.5, uGear);
    else if (mode > 3.5) {
        // An engine's glare, seen best from behind.
        colour = uEngine / max(max(uEngine.r, uEngine.g), max(uEngine.b, 1e-3));
        on = uBurn * 0.6 * smoothstep(0.45, 0.95, dot(toEye, uShip * vec3(0.0, 0.0, 1.0)));
    }
    float dist = length(c) * 1000.0;
    // From far a light stays a point of a pixel or two rather than vanish.
    // By day the glows are smaller and fainter: the sky outshines them.
    float size = max(aHow.x * (1.0 - 0.55 * uDay), dist * 0.0022) * sqrt(on);
    c += toEye * min(0.4 * aHow.x, 0.5 * dist) * 0.001;
    vec3 right = normalize(vec3(uViewProj[0][0], uViewProj[1][0], uViewProj[2][0])), up = normalize(vec3(uViewProj[0][1], uViewProj[1][1], uViewProj[2][1]));
    vCorner = q;
    vSize = size;
    vColor = colour * on * min(1.0, aHow.x / max(dist * 0.0022, 1e-6) + 0.35) * (1.0 - 0.6 * uDay);
    gl_Position = uViewProj * vec4(c + (right * q.x + up * q.y) * size * 0.001, 1.0);
})";
const char* kLampFs = R"(#version 450 core
in vec2 vCorner; in vec3 vColor; in float vSize;
uniform float uOverPicture, uHalo;
out vec4 oCol;
void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 >= 1.0) discard;
    float core = 0.85 * exp(-r2 * 26.0), halo = 0.22 * exp(-r2 * 4.0) * (1.0 - r2) * (1.0 - r2);
    if (uOverPicture < 0.5) {
        // Into the HDR picture: a hot core that the bloom spreads, and the halo where it does not.
        vec3 col = vColor * (core * 1.6 + halo * 0.25 * uHalo) + vec3(core * core) * 0.6 * max(vColor.r, max(vColor.g, vColor.b));
        oCol = vec4(col, 1.0);
        return;
    }
    float a = core + halo;
    vec3 col = vColor * a + vec3(a * a) * 0.6 * max(vColor.r, max(vColor.g, vColor.b));
    col += (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;
    oCol = vec4(max(col, 0.0), 1.0);
})";

// The hull's number as a picture: in every pixel, how far the nearest stroke of its letters is
// (0.5 on the edge of a stroke, more inside), so that it stays sharp at any size.
GLuint makeMarks() {
    using Stroke = std::vector<Point>;
    // Letters four units wide and six high, drawn with straight strokes.
    const std::vector<std::vector<Stroke>> text = {
        {{{0, 6}, {1, 0}, {2, 4}, {3, 0}, {4, 6}}},                             // W
        {{{0, 6}, {4, 0}}, {{0, 0}, {4, 6}}},                                   // X
        {{{0.8, 3}, {3.2, 3}}},                                                 // -
        {{{0, 6}, {4, 6}, {1.6, 0}}},                                           // 7
        {{{3, 0}, {3, 6}, {0, 2}, {4, 2}}},                                     // 4
        {{{0, 4.8}, {1.2, 6}, {2.8, 6}, {4, 4.8}, {4, 3.6}, {0, 0}, {4, 0}}}};  // 2
    const int width = 384, height = 96;
    const double perUnit = height / 8.4, advance = 5.4, halfStroke = 0.42, range = 0.9;
    const double left = 0.5 * (width / perUnit - (advance * (double(text.size()) - 1) + 4.0));
    std::vector<uint8_t> pixels(size_t(width) * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const double px = (x + 0.5) / perUnit - left, py = (y + 0.5) / perUnit - 1.2;
            double nearest = 1e9;
            for (size_t g = 0; g < text.size(); ++g)
                for (const Stroke& stroke : text[g])
                    for (size_t i = 0; i + 1 < stroke.size(); ++i) {
                        const double ax = stroke[i][0] + advance * double(g), ay = stroke[i][1], bx = stroke[i + 1][0] + advance * double(g), by = stroke[i + 1][1];
                        const double t = clampd(((px - ax) * (bx - ax) + (py - ay) * (by - ay)) / ((bx - ax) * (bx - ax) + (by - ay) * (by - ay)), 0.0, 1.0);
                        nearest = std::min(nearest, std::hypot(px - ax - t * (bx - ax), py - ay - t * (by - ay)));
                    }
            pixels[size_t(y) * width + x] = uint8_t(std::lround(255.0 * saturate(0.5 + (halfStroke - nearest) / (2.0 * range))));
        }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, pixels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return texture;
}

// The measures of the hull that the shader's livery needs, as definitions at the head of its source.
std::string liveryDefinitions() {
    const double doorZ = 0.5 * (kDoorZ0 + kDoorZ1);
    const Section bow = bodyAt(-14.0);
    const std::pair<const char*, double> values[] = {
        {"LE_SLOPE", kLeSlope}, {"WING_ROOT_CHORD", kWingRootTeZ - kWingRootLeZ}, {"WING_TIP_CHORD", kWingTipTeZ - kWingTipLeZ},
        {"CANOPY_Z0", kCanopyZ0}, {"DOOR_Z0", kDoorZ0}, {"DOOR_Z1", kDoorZ1}, {"DOOR_SILL", kDoorSill}, {"DOOR_HEAD", kDoorHead},
        {"BODY_ABOVE", bodyAt(doorZ).above}, {"BOW_NUMBER_Y", bow.chine + 0.025 * bow.above}, {"FIN_SPAN", kFinSpan},
        {"COCKPIT_EYE_Y", kCockpitEyeY}, {"COCKPIT_EYE_Z", kCockpitEyeZ}};
    std::string out;
    char line[128];
    for (const auto& v : values) {
        std::snprintf(line, sizeof line, "#define %s (%.5f)\n", v.first, v.second);
        out += line;
    }
    const std::pair<const char*, dvec3> points[] = {{"FOOT_A", canopy::footA(1)}, {"HEAD_A", canopy::headA(1)}, {"FOOT_B", canopy::footB(1)},
                                                    {"HEAD_B", canopy::headB(1)}, {"FOOT_C", canopy::footC(1)}, {"HEAD_C", canopy::headC(1)}};
    for (const auto& p : points) {
        std::snprintf(line, sizeof line, "#define %s vec3(%.5f, %.5f, %.5f)\n", p.first, p.second.x, p.second.y, p.second.z);
        out += line;
    }
    return out;
}

// For scripted checks: WORMHOLE_SHIP_ENGINES=THRUST[,AIR[,hyper]] makes the engines of every ship drawn
// burn at that thrust (0 to 1) in that air (0 to 1), even parked, so that the flames can be looked at
// from the ground.
struct EngineTest {
    bool on = false, hyper = false;
    double thrust = 0, air = 0;
};
const EngineTest& engineTest() {
    static const EngineTest test = [] {
        EngineTest t;
        if (const std::string engines = environment("WORMHOLE_SHIP_ENGINES"); !engines.empty()) {
            char word[16] = "";
            const int read = std::sscanf(engines.c_str(), "%lf,%lf,%15s", &t.thrust, &t.air, word);
            t.on = read >= 1;
            t.hyper = read >= 3 && std::string(word) == "hyper";
            t.thrust = saturate(t.thrust);
            t.air = saturate(t.air);
        }
        return t;
    }();
    return test;
}

}  // namespace

ShipRenderer::ShipRenderer() {
    const std::string fs = std::string("#version 450 core\n") + liveryDefinitions() + kFsHead + kSunShadowGlsl + kCityShadowGlsl + kPbrGlsl + kFsBody;
    program_ = makeProgram("ship", kVs, fs.c_str());
    depthProgram_ = makeProgram("ship shadow", kVs, kDepthFs);
    flameProgram_ = makeProgram("ship flames", kFlameVs, kFlameFs);
    lampProgram_ = makeProgram("ship lamps", kLampVs, kLampFs);
    noise_ = makeNoiseTexture3D();
    marks_ = makeMarks();

    // Both meshes in one buffer: the full one, then the light one.
    std::vector<Lamp> lamps;
    size_t canopyStart = 0;
    std::vector<ShipVertex> verts = buildShip(true, &lamps, &canopyStart);
    count_[0] = GLsizei(verts.size());
    canopyCount_ = GLsizei(verts.size() - canopyStart);
    const std::vector<ShipVertex> light = buildShip(false, nullptr);
    first_[1] = GLint(verts.size());
    count_[1] = GLsizei(light.size());
    verts.insert(verts.end(), light.begin(), light.end());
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
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, extra)));

    // The glows: those of the lights, and one behind each engine.
    for (const auto& en : kEngines) lamps.push_back({float(en[0]), float(en[1]), float(en[2] + 0.3 * en[3]), 1.0f, 1.0f, 1.0f, float(1.7 * en[3]), kEngineLamp, 0.0f});
    std::vector<Lamp> corners;
    for (const Lamp& l : lamps) corners.insert(corners.end(), 6, l);
    lampCount_ = GLsizei(corners.size());
    glGenVertexArrays(1, &lampVao_);
    glGenBuffers(1, &lampVbo_);
    glBindVertexArray(lampVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lampVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(corners.size() * sizeof(Lamp)), corners.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Lamp), reinterpret_cast<void*>(offsetof(Lamp, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Lamp), reinterpret_cast<void*>(offsetof(Lamp, r)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(Lamp), reinterpret_cast<void*>(offsetof(Lamp, size)));
    glGenVertexArrays(1, &emptyVao_);
    glBindVertexArray(0);
    if (!environment("WORMHOLE_SHIP_STATS").empty()) std::printf("ship: %d triangles, %d seen from far, %d glows\n", int(count_[0] / 3), int(count_[1] / 3), int(lamps.size()));
}

ShipRenderer::~ShipRenderer() {
    glDeleteBuffers(1, &vbo_);
    glDeleteBuffers(1, &lampVbo_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteVertexArrays(1, &lampVao_);
    glDeleteVertexArrays(1, &emptyVao_);
    glDeleteTextures(1, &noise_);
    glDeleteTextures(1, &marks_);
    glDeleteProgram(program_);
    glDeleteProgram(depthProgram_);
    glDeleteProgram(flameProgram_);
    glDeleteProgram(lampProgram_);
}

void ShipRenderer::draw(const ShipView& shown) {
    ShipView view = shown;
    if (const EngineTest& test = engineTest(); test.on) {
        view.thrust = test.thrust;
        view.air = test.air;
        view.hyperspace = test.hyper;
        view.enginesOn = true;
    }
    const bool shadow = sunShadowState().drawing;
    // The light mesh for the shadow maps and for a ship that is small on the screen.
    const int mesh = !view.cockpitOpen && (shadow || length(view.positionKm) > 0.30) ? 1 : 0;
    const GLuint program = shadow ? depthProgram_ : program_;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(program);
    setMat4(program, "uViewProj", view.viewProj);
    // Ship frame axes in world space: x = right, y = up, -z = forward.
    const Basis& b = view.ship;
    const float axes[9] = {float(b.right.x), float(b.right.y), float(b.right.z), float(b.up.x), float(b.up.y), float(b.up.z),
                           float(-b.fwd.x),  float(-b.fwd.y),  float(-b.fwd.z)};
    glUniformMatrix3fv(glGetUniformLocation(program, "uShip"), 1, GL_FALSE, axes);
    setVec3(program, "uPosition", view.positionKm);
    setFloat(program, "uGear", view.gear);
    setFloat(program, "uRamp", view.ramp);
    setFloat(program, "uSpin", std::fmod(view.time * 0.9, 2.0 * kPi));
    const Point hinge = stairHinge();
    glUniform4f(glGetUniformLocation(program, "uStairs"), float(hinge[0]), float(hinge[1]), float(kStairAngle), float(kStairStow));
    glUniform3f(glGetUniformLocation(program, "uMoves"), float(kDishX), float(kDishZ), float(kStairShort));
    const double burn = !view.enginesOn ? 0.0 : (view.hyperspace ? 1.0 : 0.06 + 0.94 * view.thrust);
    if (!shadow) {
        setVec3(program, "uSunDir", view.sunDir);
        glUniform3f(glGetUniformLocation(program, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
        if (view.hyperspace && view.enginesOn) glUniform3f(glGetUniformLocation(program, "uEngine"), 3.0f, 3.5f, 5.0f);
        else {
            // Idling, only a faint warm glow deep in the throat; the blue fire comes with the push.
            const double push = view.enginesOn ? smoothstep(0.0, 0.25, view.thrust) : 0.0;
            const double idle = view.enginesOn ? 0.02 * (1.0 - push) : 0.0;
            glUniform3f(glGetUniformLocation(program, "uEngine"), float(0.5 * burn * push + 0.9 * idle), float(1.1 * burn * push + 0.35 * idle),
                        float(2.6 * burn * push + 0.10 * idle));
        }
        setFloat(program, "uTime", std::fmod(view.time, 3600.0));
        setFloat(program, "uHeat", view.heat);
        setFloat(program, "uOverPicture", view.overPicture ? 1.0 : 0.0);
        setFloat(program, "uThrust", !view.enginesOn ? 0.0 : (view.hyperspace ? 1.0 : view.thrust));
        setVec3(program, "uVelDir", view.velDir);
        setVec3(program, "uSkyUp", view.skyUp);
        glUniform3f(glGetUniformLocation(program, "uSkyAbove"), view.skyAbove[0], view.skyAbove[1], view.skyAbove[2]);
        glUniform3f(glGetUniformLocation(program, "uSkyBelow"), view.skyBelow[0], view.skyBelow[1], view.skyBelow[2]);
        // The city's shadows, when there is one under the ship.
        const float site[9] = {float(view.siteEast.x), float(view.siteEast.y), float(view.siteEast.z), float(view.siteUp.x),    float(view.siteUp.y),
                               float(view.siteUp.z),   float(view.siteNorth.x), float(view.siteNorth.y), float(view.siteNorth.z)};
        glUniformMatrix3fv(glGetUniformLocation(program, "uSiteAxes"), 1, GL_FALSE, site);
        setVec3(program, "uSiteOrigin", view.siteOriginKm);
        bindSunShadows(program, view.siteOriginKm, view.siteEast, view.siteUp, view.siteNorth);
        setVec3(program, "uSunSite", dvec3(dot(view.sunDir, view.siteEast), dot(view.sunDir, view.siteUp), dot(view.sunDir, view.siteNorth)));
        // Without a city the map is not read, and the sun always reaches the hull.
        setFloat(program, "uCityMap", view.cityHeightTex ? 1.0 : 0.0);
        if (!view.cityHeightTex) setVec3(program, "uSunSite", dvec3(0, 1, 0));
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, view.cityHeightTex);
        setInt(program, "uCityHeight", 5);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, marks_);
        setInt(program, "uMarks", 2);
        const GroundTextures& built = builtTextures();
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D_ARRAY, built.normal);
        setInt(program, "uNormalMap", 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D_ARRAY, built.albedo);
        setInt(program, "uAlbedo", 0);
    }
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, first_[mesh], count_[mesh] - (mesh == 0 && view.cockpitOpen ? canopyCount_ : 0));
    if (!shadow) {
        // Flames and glows are light, not matter: added to the picture, without hiding anything (over
        // the finished picture, screened so that they never go past white).
        glEnable(GL_BLEND);
        if (view.overPicture) glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
        else glBlendFunc(GL_ONE, GL_ONE);
        glDepthMask(GL_FALSE);
        if (burn > 0.0 && (view.hyperspace || view.thrust > 0.0)) drawFlames(view, axes, burn);
        drawLamps(view, axes, burn);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

void ShipRenderer::drawFlames(const ShipView& view, const float* shipAxes, double burn) {
    const GLuint p = flameProgram_;
    glUseProgram(p);
    setMat4(p, "uViewProj", view.viewProj);
    glUniformMatrix3fv(glGetUniformLocation(p, "uShip"), 1, GL_FALSE, shipAxes);
    setVec3(p, "uPosition", view.positionKm);
    // The camera's axes, read back from the projection: its rows are right, up and forward, scaled.
    const float* m = view.viewProj.m;
    const dvec3 rowX(m[0], m[4], m[8]), rowY(m[1], m[5], m[9]);
    const dvec3 right = normalize(rowX), up = normalize(rowY), fwd = normalize(dvec3(m[3], m[7], m[11]));
    const double edgeX = 1.0 / length(rowX), edgeY = 1.0 / length(rowY);      // tangents of half the view
    setVec3(p, "uCamRight", right);
    setVec3(p, "uCamUp", up);
    setVec3(p, "uCamFwd", fwd);
    const double time = std::fmod(view.time, 3600.0), thrust = view.hyperspace ? 1.0 : view.thrust;
    setFloat(p, "uTime", time);
    setFloat(p, "uThrust", thrust);
    setFloat(p, "uAir", view.air);
    setFloat(p, "uHyper", view.hyperspace ? 1.0 : 0.0);
    setFloat(p, "uOverPicture", view.overPicture ? 1.0 : 0.0);
    setFloat(p, "uHalo", view.overPicture ? 1.0 : 1.0 - 0.8 * saturate(view.bloom));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(p, "uNoise", 0);
    glBindVertexArray(emptyVao_);
    // Long enough for the gas to fade, wide enough for its sheath (see kFlameFs: it widens by 0.30
    // radii per radius downstream in vacuum, 0.07 in air).
    const double length = (2.4 + 11.5 * std::pow(thrust, 0.8)) * (view.hyperspace ? 1.6 : 1.0);
    const double wide = 0.6 + 1.6 * (0.72 + lerp(0.30, 0.07, view.air) * 0.6 * length);
    const int sheets = 40;
    for (size_t e = 0; e < std::size(kEngines); ++e) {
        const double* en = kEngines[e];
        // What the box takes of the view, and of its depth.
        double lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
        bool behind = false;
        for (int c = 0; c < 8; ++c) {
            const dvec3 model(en[0] + (c & 1 ? wide : -wide) * en[3], en[1] + (c & 2 ? wide : -wide) * en[3], en[2] + (c & 4 ? length * en[3] : 0.0));
            const dvec3 rel = view.positionKm * 1000.0 + view.ship.right * model.x + view.ship.up * model.y - view.ship.fwd * model.z;
            const double depth = dot(rel, fwd);
            lo[2] = std::min(lo[2], depth);
            hi[2] = std::max(hi[2], depth);
            if (depth < 0.5) {
                behind = true;
                continue;
            }
            const double tx = dot(rel, right) / depth, ty = dot(rel, up) / depth;
            lo[0] = std::min(lo[0], tx); hi[0] = std::max(hi[0], tx);
            lo[1] = std::min(lo[1], ty); hi[1] = std::max(hi[1], ty);
        }
        if (hi[2] < 0.5) continue;      // wholly behind the camera
        if (behind) {
            lo[0] = -edgeX; hi[0] = edgeX;
            lo[1] = -edgeY; hi[1] = edgeY;
        }
        lo[0] = std::max(lo[0], -edgeX); hi[0] = std::min(hi[0], edgeX);
        lo[1] = std::max(lo[1], -edgeY); hi[1] = std::min(hi[1], edgeY);
        if (lo[0] >= hi[0] || lo[1] >= hi[1]) continue;      // out of the view
        glUniform4f(glGetUniformLocation(p, "uRect"), float(lo[0]), float(lo[1]), float(hi[0]), float(hi[1]));
        glUniform3f(glGetUniformLocation(p, "uDepth"), float(std::max(lo[2], 0.5)), float(hi[2]), float(sheets));
        glUniform4f(glGetUniformLocation(p, "uNozzle"), float(en[0]), float(en[1]), float(en[2]), float(en[3]));
        glUniform2f(glGetUniformLocation(p, "uBox"), float(wide), float(length));
        // Each flame flickers on its own, a little.
        const double flicker = 0.93 + 0.05 * std::sin(time * 43.0 + double(e) * 1.7) * std::sin(time * 29.0 + double(e)) + 0.02 * std::sin(time * 11.0 + double(e) * 2.3);
        setFloat(p, "uPower", (0.30 + 0.90 * burn) * flicker * (view.hyperspace ? 1.0 : smoothstep(0.0, 0.15, view.thrust)));
        setFloat(p, "uSeed", 0.37 * double(e));
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, sheets);
    }
}

void ShipRenderer::drawLamps(const ShipView& view, const float* shipAxes, double burn) {
    const GLuint p = lampProgram_;
    glUseProgram(p);
    setMat4(p, "uViewProj", view.viewProj);
    glUniformMatrix3fv(glGetUniformLocation(p, "uShip"), 1, GL_FALSE, shipAxes);
    setVec3(p, "uPosition", view.positionKm);
    setFloat(p, "uTime", std::fmod(view.time, 3600.0));
    setFloat(p, "uGear", view.gear);
    setFloat(p, "uOverPicture", view.overPicture ? 1.0 : 0.0);
    setFloat(p, "uHalo", view.overPicture ? 1.0 : 1.0 - 0.8 * saturate(view.bloom));
    // The engines' glare comes with their push: none while they idle.
    setFloat(p, "uBurn", 0.85 * smoothstep(0.10, 0.70, burn));
    const double sky = std::max(view.skyAbove[0], std::max(view.skyAbove[1], view.skyAbove[2]));
    setFloat(p, "uDay", smoothstep(0.04, 0.35, sky));
    if (view.hyperspace) glUniform3f(glGetUniformLocation(p, "uEngine"), 0.7f, 0.85f, 1.0f);
    else glUniform3f(glGetUniformLocation(p, "uEngine"), 0.35f, 0.55f, 1.0f);
    glBindVertexArray(lampVao_);
    glDrawArrays(GL_TRIANGLES, 0, lampCount_);
}

}  // namespace wx
