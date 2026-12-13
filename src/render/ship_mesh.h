// What the designs of the player's ship are built with (render/ship_design.h): the vertex they are
// made of, the builder that lofts, turns and smooths their bodies, the parts and lamps the shader
// knows, and the landing legs and the thrusters, which two of them share. A design's own file
// (render/ship_modern.cpp, render/ship_classic.cpp, render/ship_runic.cpp) builds its hull with these and hands back a
// ShipModel, which render/ship_renderer.cpp draws. No graphics here.
#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/hash.h"
#include "core/math.h"
#include "render/ship_design.h"

namespace wx::shipmesh {

// Part of the ship a vertex belongs to; the shader treats each differently.
constexpr float kHullPart = 0.0f, kNozzlePart = 1.0f, kBellPart = 2.0f, kGearPart = 3.0f, kGlassPart = 4.0f, kDishPart = 5.0f,
                kRampPart = 6.0f, kLightPart = 7.0f, kMetalPart = 8.0f, kDarkPart = 9.0f, kTilePart = 10.0f, kAccentPart = 11.0f, kLensPart = 12.0f;
// What a painted part is, for its livery (fourth of a vertex's extra numbers). Each design has
// zones of its own after these, which its livery (ShipModel::plating) knows.
constexpr float kBodyZone = 0.0f, kPlainZone = 1.0f, kFinZone = 2.0f;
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

inline Ring trapeze(double z, double y, double halfTop, double halfBottom, double halfHeight, double radius) {
    return {z, {{halfTop, y + halfHeight}, {-halfTop, y + halfHeight}, {-halfBottom, y - halfHeight}, {halfBottom, y - halfHeight}}, radius};
}
inline Ring rectangle(double z, double x, double y, double halfWidth, double halfHeight, double radius) {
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
            kept_.push_back(false);
        }
    }
    // A triangle of a smooth body whose corners carry the normals of the body's own shape, which
    // smooth() leaves as they are. It turns anticlockwise seen from the side the normals point to.
    void smoothFace(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& na, const dvec3& nb, const dvec3& nc, Color color, float part) {
        dvec3 cr = cross(b - a, c - a);
        const double area = 0.5 * length(cr);
        if (area < 1e-10) return;
        const bool flip = dot(cr, na + nb + nc) < 0;
        if (flip) cr = -cr;
        const dvec3 n = cr / (2.0 * area);
        const std::array<std::pair<dvec3, dvec3>, 3> corners = {{{a, na}, flip ? std::pair{c, nc} : std::pair{b, nb}, flip ? std::pair{b, nb} : std::pair{c, nc}}};
        for (const auto& [p, pn] : corners) {
            const Extra e = extraAt ? extraAt(p) : extra;
            verts.push_back({float(p.x), float(p.y), float(p.z), float(pn.x), float(pn.y), float(pn.z), color.r, color.g, color.b, part, {e[0], e[1], e[2], e[3]}});
            flat_.push_back(n);
            area_.push_back(area);
            kept_.push_back(true);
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
    // round bodies lose their facets, sharp edges stay sharp. Smooth faces keep the normals they came with.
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
            if (kept_[i]) continue;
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
    std::vector<bool> kept_;          // the vertex's normal was given (smoothFace)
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


// A light that glows round itself, drawn over the hull as a soft disc.
struct Lamp {
    float x, y, z;
    float r, g, b;
    float size;           // metres
    float mode, phase;
};

constexpr double kGroundY = -1.75;                // where the ground is under a landed ship

// A landing leg under `top`: a sleeve and its piston, braces, the links that keep the foot straight,
// a wide foot, and the two doors of its bay. It swings up about its top, forwards or aft.
void buildLeg(MeshBuilder& m, const dvec3& top, double swing, bool fine);
// A block of three small thrusters that steer the ship in space. `f`: x out of the hull, z along the block.
void buildThrusters(MeshBuilder& m, const Frame& f);

// A design, built: what the renderer needs to draw it.
struct ShipModel {
    // The mesh in full, and a lighter one without the small parts, for a ship seen from far and for
    // the shadow it throws. The full mesh ends with the canopy's glass, from `canopyStart` on, left
    // out when the ship is seen from the pilot's seat.
    std::vector<ShipVertex> fine, light;
    size_t canopyStart = 0;
    std::vector<Lamp> lamps;              // the lights that glow (the engines' glows are added by the renderer)
    // How the moving parts move: the stairs' hinge (x, y), their slope when let down, the turn that
    // folds them into the hull and how much they shorten folded; the axis the sensor turns about (x, z).
    double stairHingeX = 0, stairHingeY = 0, stairAngle = 0, stairStow = 0, stairShort = 1;
    double dishX = 0, dishZ = 0;
    // The measures of the hull that its livery needs, as definitions at the head of the shader's source,
    // and the livery itself: GLSL that paints the plating of each zone (vExtra.w), pasted into the
    // shader's main(). It sets paint, sheen, joint, rivet, lines, pane, lit and doorway from P, nModel,
    // near, a, b and zone (see kFsBody in render/ship_renderer.cpp).
    std::vector<std::pair<std::string, double>> livery;
    std::vector<std::pair<std::string, std::string>> vectors;     // more definitions, written in GLSL (vec3(...), vec4(...))
    const char* plating = "";
    const char* functions = "";           // GLSL functions that the livery calls, if it has any of its own
};

// The frame of a bubble canopy (ShipMeasures::bubble), round which the cockpit builds its members and
// on whose lines the hull's glass paints them: each member a line of points on the glass, metres from
// the pilot's eyes (x right, y up, bow towards -z), with its width across and its depth into the room.
struct CanopyMember {
    std::vector<dvec3> points;
    double width, depth;
    bool pin;             // with an orange line along it, towards the room
};
std::vector<CanopyMember> canopyMembers(const ShipMeasures& m);
// A point of a bubble canopy's glass, from the eyes: at z, `u` along the glass's outline from its foot
// on the left (-1) over the top (0) to its foot on the right (1). The foot is where the glass comes out
// of the hull, at the room's sill.
dvec3 canopyGlassPoint(const ShipMeasures& m, double z, double u);

ShipModel buildModernShip();
ShipModel buildClassicShip();
ShipModel buildRunicShip();
inline ShipModel buildShipModel(ShipDesign d) { return d == ShipDesign::Classic ? buildClassicShip() : d == ShipDesign::Runic ? buildRunicShip() : buildModernShip(); }

}  // namespace wx::shipmesh
