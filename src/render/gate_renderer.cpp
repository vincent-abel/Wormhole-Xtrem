#include "render/gate_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <string>

namespace wx {

double gateJetLengthM(double age) {
    const double reach = 7.5;
    if (age < 0.25) return 0.0;                                             // the surface is still closing in from the rim
    if (age < 0.60) return reach * (1.0 - std::pow(1.0 - (age - 0.25) / 0.35, 3.0));   // it bursts out
    if (age < 1.00) return reach + 0.3 * std::sin((age - 0.60) / 0.40 * kPi);          // hangs there
    if (age < 1.90) {                                                       // and falls back
        const double u = (age - 1.00) / 0.90;
        return reach * (1.0 - u * u * (3.0 - 2.0 * u));
    }
    const double x = age - 1.90;                                            // then swings behind the ring and settles
    return -0.6 * std::exp(-x * 2.2) * std::sin(x * 6.5);
}

namespace {

// What a vertex belongs to; the shaders move and shade each kind in its own way.
constexpr float kRing = 0, kBand = 1, kTrack = 2, kLockBody = 3, kChevron = 4, kBandRib = 5, kDeck = 6, kLens = 7, kSteps = 8, kStone = 9,
                kAlloy = 10, kKey = 11, kDome = 12, kPlate = 13, kLamp = 14;
constexpr double kPanelTilt = 0.49;      // radians: slope of the console's panel
constexpr int kRingSegments = 360;

struct GateVertex {
    float px, py, pz, nx, ny, nz, u, v, kind, aux;
};

// A point is `o + x a + y b + z c` in a frame.
struct Frame {
    dvec3 o, x, y, z;
};
// A point of a profile to turn round an axis: its distance from the axis and its height along it.
struct ProfilePoint {
    double r, h;
    bool round = false;     // the two faces that meet here blend into each other
    float kind = -1;        // of the face that starts here, when it differs from the rest
};

class Builder {
public:
    std::vector<GateVertex> verts;

    void push(const dvec3& p, const dvec3& n, double u, double v, float kind, float aux) {
        verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), float(u), float(v), kind, aux});
    }
    // A flat triangle whose normal points away from `inside`.
    void tri(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& inside, float kind, float aux, const dvec3* uv = nullptr) {
        dvec3 n = cross(b - a, c - a);
        if (length(n) < 1e-12) return;
        n = normalize(n);
        if (dot(n, (a + b + c) / 3.0 - inside) < 0) n = -n;
        const dvec3 zero;
        const dvec3* t = uv ? uv : &zero;
        push(a, n, uv ? t[0].x : 0, uv ? t[0].y : 0, kind, aux);
        push(b, n, uv ? t[1].x : 0, uv ? t[1].y : 0, kind, aux);
        push(c, n, uv ? t[2].x : 0, uv ? t[2].y : 0, kind, aux);
    }
    void quad(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, const dvec3& inside, float kind, float aux) {
        tri(a, b, c, inside, kind, aux);
        tri(a, c, d, inside, kind, aux);
    }
    // Turns a profile round the frame's z axis. The profile runs anticlockwise in the (distance,
    // height) plane, so the outside is on its right. u counts `repeats` texture tiles per turn, v
    // counts `tilesPerMetre` along the profile.
    void revolve(const Frame& f, const std::vector<ProfilePoint>& profile, int segments, float kind, float aux, double repeats, double tilesPerMetre,
                 bool closed = false, double from = 0.0, double to = 2 * kPi) {
        const size_t count = profile.size(), edges = closed ? count : count - 1;
        std::vector<dvec3> edgeNormal(edges);     // x = along the radius, y = along the axis
        for (size_t i = 0; i < edges; ++i) {
            const ProfilePoint& a = profile[i];
            const ProfilePoint& b = profile[(i + 1) % count];
            edgeNormal[i] = normalize(dvec3(b.h - a.h, -(b.r - a.r), 0));
        }
        auto pointNormal = [&](size_t point, size_t edge) {
            if (!profile[point].round) return edgeNormal[edge];
            const size_t before = (point + count - 1) % count;
            if (!closed && (point == 0 || point == count - 1)) return edgeNormal[edge];
            return normalize(edgeNormal[before % edges] + edgeNormal[point % edges]);
        };
        double along = 0;
        for (size_t i = 0; i < edges; ++i) {
            const ProfilePoint& a = profile[i];
            const ProfilePoint& b = profile[(i + 1) % count];
            const double len = std::hypot(b.r - a.r, b.h - a.h);
            const dvec3 na = pointNormal(i, i), nb = pointNormal((i + 1) % count, i);
            const float k = a.kind >= 0 ? a.kind : kind;
            for (int s = 0; s < segments; ++s) {
                const double a0 = from + (to - from) * s / segments, a1 = from + (to - from) * (s + 1) / segments;
                auto at = [&](const ProfilePoint& p, double angle) { return f.o + (f.x * std::cos(angle) + f.y * std::sin(angle)) * p.r + f.z * p.h; };
                auto nrm = [&](const dvec3& n, double angle) { return (f.x * std::cos(angle) + f.y * std::sin(angle)) * n.x + f.z * n.y; };
                const double u0 = repeats * s / segments, u1 = repeats * (s + 1) / segments;
                const double v0 = along * tilesPerMetre, v1 = (along + len) * tilesPerMetre;
                if (a.r < 1e-9 && b.r < 1e-9) continue;
                push(at(a, a0), nrm(na, a0), u0, v0, k, aux); push(at(a, a1), nrm(na, a1), u1, v0, k, aux); push(at(b, a1), nrm(nb, a1), u1, v1, k, aux);
                push(at(a, a0), nrm(na, a0), u0, v0, k, aux); push(at(b, a1), nrm(nb, a1), u1, v1, k, aux); push(at(b, a0), nrm(nb, a0), u0, v1, k, aux);
            }
            along += len;
        }
    }
    // A box with its twelve edges and eight corners cut off. With `faceUv`, u and v run from 0 to 1
    // across the box along the frame's x and z, for what is drawn on its top.
    void chamferBox(const Frame& f, const dvec3& half, double bevel, float kind, float aux, bool faceUv = false) {
        const double h[3] = {half.x, half.y, half.z};
        const dvec3 axis[3] = {f.x, f.y, f.z};
        // The vertex of the face across `a`, at the corner of signs s.
        auto vertex = [&](int a, const int s[3]) {
            dvec3 p = f.o;
            for (int i = 0; i < 3; ++i) p += axis[i] * (s[i] * (i == a ? h[i] : h[i] - bevel));
            return p;
        };
        auto emit = [&](const dvec3& a, const dvec3& b, const dvec3& c) {
            if (!faceUv) { tri(a, b, c, f.o, kind, aux); return; }
            dvec3 uv[3];
            const dvec3* p[3] = {&a, &b, &c};
            for (int i = 0; i < 3; ++i) uv[i] = {0.5 + 0.5 * dot(*p[i] - f.o, f.x) / half.x, 0.5 + 0.5 * dot(*p[i] - f.o, f.z) / half.z, 0};
            tri(a, b, c, f.o, kind, aux, uv);
        };
        for (int a = 0; a < 3; ++a) {
            const int b = (a + 1) % 3, c = (a + 2) % 3;
            for (int sa : {-1, 1}) {
                int s[4][3];
                const int sb[4] = {-1, 1, 1, -1}, sc[4] = {-1, -1, 1, 1};
                for (int i = 0; i < 4; ++i) { s[i][a] = sa; s[i][b] = sb[i]; s[i][c] = sc[i]; }
                emit(vertex(a, s[0]), vertex(a, s[1]), vertex(a, s[2]));
                emit(vertex(a, s[0]), vertex(a, s[2]), vertex(a, s[3]));
                // The edge shared with the faces across b.
                for (int sbb : {-1, 1}) {
                    int lo[3], hi[3];
                    lo[a] = hi[a] = sa; lo[b] = hi[b] = sbb; lo[c] = -1; hi[c] = 1;
                    emit(vertex(a, lo), vertex(a, hi), vertex(b, hi));
                    emit(vertex(a, lo), vertex(b, hi), vertex(b, lo));
                }
            }
        }
        for (int sx : {-1, 1})
            for (int sy : {-1, 1})
                for (int sz : {-1, 1}) {
                    const int s[3] = {sx, sy, sz};
                    emit(vertex(0, s), vertex(1, s), vertex(2, s));
                }
    }
    // Part of a sphere of the given radius, from its pole on the frame's z axis down to `angle` from
    // the pole; its rim lies in the frame's x-y plane.
    void cap(const Frame& f, double radius, double angle, float kind, float aux, int rings = 12, int sides = 32) {
        auto at = [&](int i, int j, dvec3& n) {
            const double lat = angle * i / rings, lon = 2 * kPi * j / sides;
            n = (f.x * std::cos(lon) + f.y * std::sin(lon)) * std::sin(lat) + f.z * std::cos(lat);
            return f.o + n * radius - f.z * (radius * std::cos(angle));
        };
        for (int i = 0; i < rings; ++i)
            for (int j = 0; j < sides; ++j) {
                dvec3 n00, n01, n11, n10;
                const dvec3 p00 = at(i, j, n00), p01 = at(i, j + 1, n01), p11 = at(i + 1, j + 1, n11), p10 = at(i + 1, j, n10);
                if (i > 0) { push(p00, n00, 0, 0, kind, aux); push(p01, n01, 0, 0, kind, aux); push(p11, n11, 0, 0, kind, aux); }
                push(p00, n00, 0, 0, kind, aux); push(p11, n11, 0, 0, kind, aux); push(p10, n10, 0, 0, kind, aux);
            }
    }
    // A slab under a four-sided top (given anticlockwise seen from above), down to height `floor`.
    void slab(const dvec3 top[4], double floor, float kind) {
        dvec3 centre;
        for (int i = 0; i < 4; ++i) centre += top[i] / 4.0;
        centre.y = floor;
        quad(top[0], top[1], top[2], top[3], centre, kind, 0);
        for (int i = 0; i < 4; ++i) {
            const dvec3& a = top[i];
            const dvec3& b = top[(i + 1) % 4];
            quad(a, b, dvec3(b.x, floor, b.z), dvec3(a.x, floor, a.z), centre, kind, 0);
        }
    }
};


// A block that follows the ring: a section {distance from the axis, height}, convex and given
// anticlockwise, turned round the frame's z axis from one angle to another and closed at both ends.
void arcBlock(Builder& b, const Frame& f, const std::vector<ProfilePoint>& section, double from, double to, int segments, float kind, float aux) {
    b.revolve(f, section, segments, kind, aux, 32 * (to - from) / (2 * kPi), 1.0 / 0.9, true, from, to);
    dvec3 middle;
    const double mid = 0.5 * (from + to);
    for (const ProfilePoint& p : section) middle += f.o + (f.x * std::cos(mid) + f.y * std::sin(mid)) * p.r + f.z * p.h;
    middle = middle / double(section.size());
    for (double angle : {from, to}) {
        auto at = [&](const ProfilePoint& p) { return f.o + (f.x * std::cos(angle) + f.y * std::sin(angle)) * p.r + f.z * p.h; };
        for (size_t i = 1; i + 1 < section.size(); ++i) b.tri(at(section[0]), at(section[i]), at(section[i + 1]), middle, kind, aux);
    }
}

// A convex outline in the frame's x-y plane raised along z from `bottom` to `top`, its top edge cut
// off by `bevel`; with `apex` > 0, the top rises to a point that much higher, cut in facets like a gem.
void extrude(Builder& b, const Frame& f, std::vector<dvec3> outline, double bottom, double top, double bevel, float kind, float aux, double apex = 0.0) {
    const size_t n = outline.size();
    double area = 0;
    for (size_t i = 0; i < n; ++i) area += outline[i].x * outline[(i + 1) % n].y - outline[(i + 1) % n].x * outline[i].y;
    if (area < 0) std::reverse(outline.begin(), outline.end());
    // The outline moved inwards by the bevel.
    std::vector<dvec3> inset(n);
    dvec3 centre;
    for (size_t i = 0; i < n; ++i) {
        const dvec3 &prev = outline[(i + n - 1) % n], &here = outline[i], &next = outline[(i + 1) % n];
        const dvec3 d0 = normalize(here - prev), d1 = normalize(next - here);
        const dvec3 n0(-d0.y, d0.x, 0), n1(-d1.y, d1.x, 0);
        inset[i] = here + (n0 + n1) * (bevel / (1.0 + dot(n0, n1)));
        centre += here / double(n);
    }
    auto at = [&](const dvec3& p, double h) { return f.o + f.x * p.x + f.y * p.y + f.z * h; };
    const dvec3 inside = at(centre, 0.5 * (bottom + top));
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        b.quad(at(outline[i], bottom), at(outline[j], bottom), at(outline[j], top - bevel), at(outline[i], top - bevel), inside, kind, aux);
        b.quad(at(outline[i], top - bevel), at(outline[j], top - bevel), at(inset[j], top), at(inset[i], top), inside, kind, aux);
        b.tri(at(centre, bottom), at(outline[i], bottom), at(outline[j], bottom), inside, kind, aux);
        b.tri(at(centre, top + apex), at(inset[i], top), at(inset[j], top), inside, kind, aux);
    }
}

// The ring's section, from the bore to the outer face, on one side of its middle plane: {distance
// from the axis, distance from the middle plane}. A lip with a fine groove borders the bore; the band
// of signs turns in the recess between 4.08 and 4.63 m; the outer face carries the blocks and the lock
// housings, and a channel runs round the outer rim.
const ProfilePoint kRingSection[] = {
    {3.95, 0.300, false}, {3.962, 0.345, true}, {3.99, 0.372, true}, {4.025, 0.380, false},                       // the lip
    {4.038, 0.380, false}, {4.046, 0.362, false}, {4.054, 0.380, false},                                            // its groove
    {4.068, 0.380, false}, {4.08, 0.368, false}, {4.08, 0.300, false},                                               // down into the recess
    {4.63, 0.300, false}, {4.63, 0.405, false}, {4.642, 0.432, true}, {4.668, 0.445, true},                        // and out of it
    {5.00, 0.445, false}, {5.045, 0.432, true}, {5.075, 0.40, true}, {5.085, 0.36, false},                          // the outer edge
    {5.085, 0.18, false}, {5.06, 0.16, false}, {5.06, 0.07, false}, {5.085, 0.05, false}, {5.085, 0.000, false}};  // the channel
constexpr double kHousingHalfTurn = 0.52 / (2 * kPi * 4.85);     // half the width of a housing, in turns
constexpr double kSeamTurn = 0.05 / (2 * kPi * 4.85);            // width of a seam between two blocks

std::vector<GateVertex> buildGate() {
    Builder b;
    const dvec3 east(1, 0, 0), up(0, 1, 0), north(0, 0, 1);
    const dvec3 centre(0, kGateCentreHeightM, 0);

    // The platform: three round steps with eased edges, turned round the vertical, each edge capped
    // with a metal nosing, and lamps set in the riser of the top step.
    const Frame ground{{0, 0, 0}, east, north, up};
    b.revolve(ground,
              {{9.0, -1.0}, {9.0, 0.36}, {8.985, 0.39, true}, {8.955, 0.40}, {7.5, 0.40}, {7.5, 0.76}, {7.485, 0.79, true}, {7.455, 0.80},
               {6.0, 0.80}, {6.0, 1.16}, {5.985, 1.19, true}, {5.955, 1.20}, {0.0, 1.20}},
              256, kSteps, 0, 1, 1);
    for (double r : {9.0, 7.5, 6.0}) {
        const double h = r > 8 ? 0.40 : r > 7 ? 0.80 : 1.20;
        b.revolve(ground, {{r + 0.012, h - 0.09}, {r + 0.012, h - 0.012, true}, {r, h + 0.008, true}, {r - 0.03, h + 0.012}, {r - 0.13, h + 0.012}, {r - 0.14, h}},
                  256, kAlloy, 0, 24, 2);
    }
    for (int i = 0; i < 28; ++i) {
        const double a = 2 * kPi * (i + 0.5) / 28;
        const dvec3 radial(std::sin(a), 0, std::cos(a)), tangent(std::cos(a), 0, -std::sin(a));
        if (std::fabs(6.0 * radial.x) < 2.2 && radial.z < 0) continue;      // where the ramp comes up
        b.chamferBox({radial * 6.01 + up * 1.0, tangent, up, radial}, {0.16, 0.022, 0.02}, 0.008, kLamp, 0);
    }
    // The ramp that climbs the steps from the south: a stone bed with a ribbed metal deck, metal
    // kerbs with lamps along their inner face, and a railing on each side.
    {
        const double z0 = -12.6, z1 = -5.9, top = kGatePlatformM;
        const dvec3 deck[4] = {{-1.6, 0, z0}, {1.6, 0, z0}, {1.6, top, z1}, {-1.6, top, z1}};
        b.slab(deck, -0.4, kStone);
        const dvec3 slope = normalize(dvec3(0, top, z1 - z0)), normal = normalize(cross(slope, east)) * -1.0;
        const double length = std::hypot(top, z1 - z0);
        const dvec3 middle(0, top * 0.5, 0.5 * (z0 + z1));
        const dvec3 n = normal.y > 0 ? normal : -normal;
        b.chamferBox({middle + n * 0.01, east, n, slope}, {1.58, 0.022, length * 0.5}, 0.012, kDeck, 0, true);
        for (double side : {-1.0, 1.0}) {
            b.chamferBox({middle + east * (side * 1.71) + n * 0.06, east, n, slope}, {0.11, 0.12, length * 0.5 + 0.05}, 0.025, kAlloy, 0);
            for (int i = 0; i < 9; ++i) {
                const double t = (i + 0.5) / 9.0;
                b.chamferBox({middle + slope * ((t - 0.5) * length) + east * (side * 1.597) + n * 0.10, slope, east, n}, {0.07, 0.006, 0.018}, 0.003, kLamp, 1);
            }
            for (int i = 0; i <= 5; ++i) {
                const double t = 0.04 + 0.92 * i / 5.0;
                const dvec3 foot = middle + slope * ((t - 0.5) * length) + east * (side * 1.71) + n * 0.18;
                b.chamferBox({foot + up * 0.50, east, up, north}, {0.032, 0.50, 0.032}, 0.01, kAlloy, 0);
            }
            for (double height : {0.62, 1.0})
                b.chamferBox({middle + east * (side * 1.71) + n * 0.18 + up * height, east, n, slope}, {0.03, 0.03, length * 0.47}, 0.012, kAlloy, 0);
        }
    }
    // Two stone blocks hold the foot of the ring, and a metal sill bridges its opening.
    for (double side : {-1.0, 1.0}) {
        b.chamferBox({{side * 3.55, 1.72, 0}, east, up, north}, {0.78, 0.56, 0.86}, 0.06, kStone, 0);
        b.chamferBox({{side * 3.85, 2.48, 0}, east, up, north}, {0.50, 0.24, 0.70}, 0.05, kStone, 0);
        b.chamferBox({{side * 3.55, 2.30, 0}, east, up, north}, {0.82, 0.035, 0.90}, 0.015, kAlloy, 0);
    }
    b.chamferBox({{0, 1.255, 0}, east, up, north}, {2.35, 0.06, 0.66}, 0.022, kAlloy, 0);

    // The ring: its section turned round the gate's axis, front and back alike. Thirty-two texture
    // tiles go round it.
    {
        std::vector<ProfilePoint> section;
        const size_t n = std::size(kRingSection);
        for (size_t i = 0; i < n; ++i) section.push_back({kRingSection[i].r, -kRingSection[i].h, kRingSection[i].round});
        for (size_t i = n - 1; i-- > 0;) section.push_back({kRingSection[i].r, kRingSection[i].h, kRingSection[i].round});
        section.back().kind = kTrack;      // the last face closes the loop along the bore
        b.revolve({centre, east, up, north}, section, kRingSegments, kRing, 0, 32, 1.0 / 0.9, true);
    }
    // The band of signs, one on each face: u is the position round the ring in turns, v goes from
    // the inner edge (0) to the outer one (1); aux tells the face (-1 south, +1 north).
    for (double face : {-1.0, 1.0}) {
        struct Edge { double r0, h0, r1, h1; };
        const Edge edges[] = {{4.10, 0.300, 4.10, 0.340}, {4.10, 0.340, 4.115, 0.355}, {4.115, 0.355, 4.595, 0.355}, {4.595, 0.355, 4.61, 0.340},
                              {4.61, 0.340, 4.61, 0.300}};
        for (const Edge& e : edges) {
            const dvec3 n2 = normalize(dvec3(-(e.h1 - e.h0), 0, e.r1 - e.r0));    // x = radial, z = out of the face
            for (int s = 0; s < kRingSegments; ++s) {
                auto at = [&](double r, double h, int step, double& turn) {
                    turn = double(step) / kRingSegments;
                    const double a = kPi / 2 - 2 * kPi * turn;
                    return centre + dvec3(r * std::cos(a), r * std::sin(a), face * h);
                };
                auto nrm = [&](int step) {
                    const double a = kPi / 2 - 2 * kPi * double(step) / kRingSegments;
                    return dvec3(n2.x * std::cos(a), n2.x * std::sin(a), face * n2.z);
                };
                auto v = [&](double r) { return (r - 4.115) / (4.595 - 4.115); };
                double t0, t1;
                const dvec3 p00 = at(e.r0, e.h0, s, t0), p01 = at(e.r0, e.h0, s + 1, t1), p11 = at(e.r1, e.h1, s + 1, t1), p10 = at(e.r1, e.h1, s, t0);
                b.push(p00, nrm(s), t0, v(e.r0), kBand, float(face)); b.push(p01, nrm(s + 1), t1, v(e.r0), kBand, float(face)); b.push(p11, nrm(s + 1), t1, v(e.r1), kBand, float(face));
                b.push(p00, nrm(s), t0, v(e.r0), kBand, float(face)); b.push(p11, nrm(s + 1), t1, v(e.r1), kBand, float(face)); b.push(p10, nrm(s), t0, v(e.r1), kBand, float(face));
            }
        }
        // Raised ribs part the plates of the signs.
        for (int k = 0; k < kGateSymbols; ++k) {
            const double a = kPi / 2 - 2 * kPi * k / kGateSymbols;
            const dvec3 out(std::cos(a), std::sin(a), 0), along(std::sin(a), -std::cos(a), 0);
            b.chamferBox({centre + out * 4.355 + north * (face * 0.362), along, out, north}, {0.014, 0.245, 0.016}, 0.006, kBandRib, float(face));
        }
    }
    // The nine lock housings, and between each two of them three blocks raised on both faces, parted
    // by deep seams.
    for (int h = 0; h < kGateHousings; ++h) {
        const double turn = double(h) / kGateHousings;
        const double a = kPi / 2 - 2 * kPi * turn;
        const dvec3 out(std::cos(a), std::sin(a), 0), along(std::sin(a), -std::cos(a), 0);
        const float id = float(h);
        // The body that wraps the outer rim, and the cap on top of it.
        b.chamferBox({centre + out * 5.17, along, out, north}, {0.50, 0.13, 0.50}, 0.035, kLockBody, id);
        b.chamferBox({centre + out * 5.36, along, out, north}, {0.38, 0.07, 0.40}, 0.025, kLockBody, id);
        for (double face : {-1.0, 1.0}) {
            const Frame on{centre, along, out, north * face};
            // A back plate, the two arms of the V that clamp the sign, the crystal between them and
            // the bar across their tops.
            extrude(b, on, {{-0.52, 5.32, 0}, {0.52, 5.32, 0}, {0.24, 4.62, 0}, {-0.24, 4.62, 0}}, 0.43, 0.51, 0.022, kLockBody, id);
            for (double sx : {-1.0, 1.0})
                extrude(b, on, {{sx * 0.48, 5.28, 0}, {sx * 0.30, 5.28, 0}, {0.0, 4.70, 0}, {0.0, 4.52, 0}}, 0.50, 0.61, 0.022, kChevron, id);
            extrude(b, on, {{-0.20, 5.22, 0}, {0.20, 5.22, 0}, {0.0, 4.76, 0}}, 0.50, 0.565, 0.015, kLens, id, 0.04);
            extrude(b, on, {{-0.50, 5.27, 0}, {0.50, 5.27, 0}, {0.50, 5.36, 0}, {-0.50, 5.36, 0}}, 0.50, 0.60, 0.02, kLockBody, id);
            // The blocks of the gap that follows, clockwise.
            const Frame ring{centre, east, up, north * face};
            const double from = turn + kHousingHalfTurn, span = (1.0 / kGateHousings - 2 * kHousingHalfTurn) / 3.0;
            for (int j = 0; j < 3; ++j) {
                const double t0 = from + span * j + (j > 0 ? kSeamTurn * 0.5 : 0), t1 = from + span * (j + 1) - (j < 2 ? kSeamTurn * 0.5 : 0);
                arcBlock(b, ring, {{4.69, 0.44}, {4.99, 0.44}, {4.99, 0.466}, {4.978, 0.478}, {4.702, 0.478}, {4.69, 0.466}}, kPi / 2 - 2 * kPi * t0,
                         kPi / 2 - 2 * kPi * t1, 14, kRing, 0);
            }
        }
    }

    // The console: a stone pedestal that carries a round, slanted metal head. Round the dome that
    // sets the gate off, the 36 keys stand in two rings of eighteen.
    {
        const double z = -kConsoleDistanceM;
        b.revolve({{0, 0, z}, east, north, up},
                  {{0.60, -0.3}, {0.60, 0.05}, {0.585, 0.085, true}, {0.55, 0.10}, {0.42, 0.11}, {0.37, 0.14, true}, {0.33, 0.22, true}, {0.265, 0.78, true},
                   {0.270, 0.84, true}, {0.30, 0.90, true}, {0.30, 0.93}, {0.0, 0.93}},
                  72, kStone, 0, 1, 1);
        const dvec3 slope(0, std::sin(kPanelTilt), std::cos(kPanelTilt)), normal(0, std::cos(kPanelTilt), -std::sin(kPanelTilt));
        const dvec3 head(0, 1.10, z);
        const Frame face{head, east, slope, normal};
        b.revolve(face, {{0.0, -0.08}, {0.50, -0.08}, {0.60, -0.04, true}, {0.64, 0.02, true}, {0.64, 0.045, true}, {0.62, 0.07, true}, {0.59, 0.075},
                         {0.59, 0.06}, {0.0, 0.06}},
                  96, kAlloy, 0, 6, 2);
        b.revolve(face, {{0.255, 0.062}, {0.585, 0.062}, {0.585, 0.074}, {0.255, 0.074}}, 96, kPlate, 0, 1, 1, true);
        for (int symbol = 0; symbol < kGateSymbols; ++symbol) {
            const int ring = symbol / 18, slot = symbol % 18;
            const double a = kPi / 2 - 2 * kPi * slot / 18.0 - (ring == 1 ? kPi / 18 : 0.0);
            const dvec3 radial = east * std::cos(a) + slope * std::sin(a), tangent = east * std::sin(a) - slope * std::cos(a);
            const double r = ring == 0 ? 0.335 : 0.485;
            const dvec3 half = ring == 0 ? dvec3(0.042, 0.018, 0.046) : dvec3(0.058, 0.018, 0.052);
            b.chamferBox({head + radial * r + normal * 0.092, tangent, normal, radial}, half, 0.009, kKey, float(symbol), true);
        }
        const Frame dome{head + normal * 0.072, east, slope, normal};
        b.cap(dome, 0.20, 1.13, kDome, 0, 16, 48);
        b.revolve(dome, {{0.181, 0.0}, {0.245, 0.0}, {0.245, 0.028, true}, {0.222, 0.046, true}, {0.196, 0.046, true}, {0.181, 0.028}}, 56, kAlloy, 0, 1, 1);
    }
    return b.verts;
}

// ---------------------------------------------------------------------------------------------
// The solid parts.

const char* kSolidVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec2 aUv; layout(location=3) in vec2 aKind;
uniform float uBandTurn, uCentreY;
uniform float uChevronMove[9];
uniform int uKeys[7];
uniform vec3 uSunDir;
out vec3 vRel; out vec3 vPos; out vec3 vRest; out vec3 vNormal; out vec3 vSun; out vec2 vUv;
flat out float vKind; flat out float vAux;
void main() {
    vec3 p = aPos, n = aNormal;
    int kind = int(aKind.x + 0.5);
    if (kind == 1 || kind == 5) {
        // The band of signs turns round the gate's axis, clockwise seen from the south.
        float a = -6.2831853 * uBandTurn, c = cos(a), s = sin(a);
        vec2 d = p.xy - vec2(0.0, uCentreY);
        p.xy = vec2(0.0, uCentreY) + vec2(d.x * c - d.y * s, d.x * s + d.y * c);
        n.xy = vec2(n.x * c - n.y * s, n.x * s + n.y * c);
    }
    if (kind == 4 || kind == 7) {
        // A housing locking: the V and its crystal slide down onto the sign.
        int h = int(aKind.y + 0.5);
        float a = 1.5707963 - 6.2831853 * float(h) / 9.0;
        p.xy -= vec2(cos(a), sin(a)) * uChevronMove[h];
    }
    if (kind == 11) {
        // A key that has been pressed stays down.
        int symbol = int(aKind.y + 0.5);
        for (int i = 0; i < 7; ++i)
            if (uKeys[i] == symbol) p -= vec3(0.0, 0.8823, -0.4706) * 0.013;
    }
    vRel = placed(p);
    vPos = p;
    vRest = aPos;
    vNormal = n;
    vSun = transpose(uAxes) * uSunDir;
    vUv = aUv;
    vKind = aKind.x;
    vAux = aKind.y;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

// Physically based shading in the site's own axes (y up): a microfacet highlight for the sun, the sky
// and the lit ground mirrored according to the roughness, and the gate's own lamps.
const char* kSolidFs = R"(
in vec3 vRel; in vec3 vPos; in vec3 vRest; in vec3 vNormal; in vec3 vSun; in vec2 vUv;
flat in float vKind; flat in float vAux;
uniform sampler2DArray uAlbedo, uNormalMap, uSigns;
uniform vec3 uCameraM;
uniform int uLocks;
uniform int uDialled[7];
uniform int uKeys[7];
uniform float uOpen, uDial, uLockFlash, uDome, uCentreY, uTopFlash;
uniform int uHousingLock[9];
uniform float uLockTurn[7];
uniform vec3 uConsoleHead;
uniform float uHousingHalf;
out vec4 oCol;
const float kPi = 3.14159265;
float smoothNoiseLite(vec3 p) { return texture(uNoise, p * 0.05).r * 2.0 - 1.0; }

struct Surface {
    vec3 albedo;
    float metal, rough, ao;
    vec3 n;
};

// What a mirror facing `dir` shows: sky, lighter at the horizon, and the ground under it; a rough
// surface blurs the line between the two.
vec3 surroundings(vec3 dir, float rough) {
    // Seen in dull metal, the sky is mostly its brightness: half of its colour is kept.
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    vec3 zenith = mix(vec3(grey), uSky, 0.5);
    vec3 horizon = mix(vec3(grey), uSky, 0.25) * 1.35 + 0.015;
    vec3 air = mix(horizon, zenith, smoothstep(0.0, 0.7, dir.y));
    vec3 ground = vec3(0.34, 0.32, 0.30) * (uSunColor * max(vSun.y, 0.0) * 0.8 + zenith * 0.45 + 0.01);
    return mix(ground, air, smoothstep(-0.08 - rough * 0.5, 0.08 + rough * 0.5, dir.y));
}

// A material laid along the three axes and blended by how much the surface faces each.
void triplanar(vec3 p, vec3 n, float layer, float tile, out Surface s) {
    vec3 w = pow(abs(n), vec3(6.0));
    w /= w.x + w.y + w.z;
    vec3 q = p / tile;
    vec4 ax = texture(uAlbedo, vec3(q.zy, layer)), ay = texture(uAlbedo, vec3(q.xz, layer)), az = texture(uAlbedo, vec3(q.xy, layer));
    vec4 nx = texture(uNormalMap, vec3(q.zy, layer)), ny = texture(uNormalMap, vec3(q.xz, layer)), nz = texture(uNormalMap, vec3(q.xy, layer));
    vec4 a = ax * w.x + ay * w.y + az * w.z, m = nx * w.x + ny * w.y + nz * w.z;
    s.albedo = a.rgb * a.rgb;
    s.metal = a.a;
    s.rough = m.b;
    s.ao = m.a;
    vec2 tx = nx.xy * 2.0 - 1.0, ty = ny.xy * 2.0 - 1.0, tz = nz.xy * 2.0 - 1.0;
    vec3 bump = w.x * vec3(0.0, tx.y, tx.x) + w.y * vec3(ty.x, 0.0, ty.y) + w.z * vec3(tz.x, tz.y, 0.0);
    s.n = normalize(n + bump * 1.3);
}
// A material laid by the mesh's own coordinates, `t` being the direction along which u grows.
void mapped(vec2 uv, vec3 n, vec3 t, float layer, out Surface s) {
    vec4 a = texture(uAlbedo, vec3(uv, layer)), m = texture(uNormalMap, vec3(uv, layer));
    s.albedo = a.rgb * a.rgb;
    s.metal = a.a;
    s.rough = m.b;
    s.ao = m.a;
    vec2 d = m.xy * 2.0 - 1.0;
    s.n = normalize(n + (t * d.x + cross(n, t) * d.y) * 1.3);
}

vec3 shade(Surface s, vec3 view) {
    vec3 n = s.n;
    float nv = max(dot(n, view), 1e-3), nl = max(dot(n, vSun), 0.0);
    vec3 h = normalize(vSun + view);
    float nh = max(dot(n, h), 0.0), vh = max(dot(view, h), 0.0);
    float a = s.rough * s.rough, a2 = a * a;
    float d = a2 / (kPi * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0));
    float k = (s.rough + 1.0) * (s.rough + 1.0) / 8.0;
    float g = (nl / (nl * (1.0 - k) + k)) * (nv / (nv * (1.0 - k) + k));
    vec3 f0 = mix(vec3(0.04), s.albedo, s.metal);
    vec3 f = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 diffuse = s.albedo * (1.0 - s.metal);
    // The towers of a city throw their shadows on the gate too.
    vec3 col = (diffuse + min(d * g / (4.0 * nl * nv + 1e-4), 60.0) * f * kPi) * nl * uSunColor * cityShadow(vPos);
    // The rest of the world: the sky and the ground as a soft light, and as a reflection.
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * n.y;
    vec3 around = mix(vec3(grey), uSky, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * (grey + 0.3 * max(vSun.y, 0.0)) * (1.0 - upward) + 0.02;
    vec3 fa = f0 + (max(vec3(1.0 - s.rough), f0) - f0) * pow(1.0 - nv, 5.0);
    col += (diffuse * around + surroundings(reflect(-view, n), s.rough) * fa) * s.ao;
    return col;
}

void main() {
    int kind = int(vKind + 0.5);
    vec3 n = normalize(vNormal);
    vec3 view = normalize(uCameraM - vPos);
    if (dot(n, view) < 0.0 && (kind == 8 || kind == 9)) n = -n;
    vec2 fromAxis = vPos.xy - vec2(0.0, uCentreY);
    float radius = length(fromAxis);
    vec2 outward = fromAxis / max(radius, 1e-4);
    vec3 along = vec3(outward.y, -outward.x, 0.0);                 // clockwise round the ring, seen from the south
    float turn = fract((1.5707963 - atan(fromAxis.y, fromAxis.x)) / 6.2831853);
    // Large, slow changes of tone, so that no two metres of the gate look alike.
    float patches = rich(vRest * 0.13) * 0.6 + rich(vRest * 0.41 + 0.3) * 0.4;
    // Grime washed down the faces by the rain, in long streaks.
    float streaks = rich(vec3(vRest.x * 2.3, vRest.y * 0.12, vRest.z * 2.3 + 0.7));
    float pixel = length(fwidth(vRest)) + 1e-4;

    Surface s;
    vec3 glow = vec3(0.0);
    if (kind == 0 || kind == 2 || kind == 5) {
        mapped(vUv, n, along, 0.0, s);
        if (kind == 5) triplanar(vRest, n, 0.0, 0.9, s);
        // Heavy weathered metal, grey with a cold blue cast, dulled like old stone.
        s.albedo *= vec3(0.78, 0.90, 1.10) * (0.70 + 0.55 * patches) * (0.80 + 0.30 * streaks);
        s.metal *= 0.65;
        s.rough = clamp(s.rough * 1.1 + 0.05, 0.0, 1.0);
        // Seams continue those between the raised blocks across the lip, the recess and the rim; dust
        // gathers in the corners of the recess.
        float g = fract(turn * 9.0), g0 = 9.0 * uHousingHalf, span = (1.0 - 2.0 * g0) / 3.0;
        float toSeam = min(abs(g - g0 - span), abs(g - g0 - 2.0 * span)) / 9.0 * 6.2831853 * radius;
        float joint = (1.0 - smoothstep(0.012, 0.012 + pixel, toSeam)) * clamp(0.03 / pixel, 0.0, 1.0) * (kind == 5 ? 0.0 : 1.0);
        s.albedo *= 1.0 - 0.8 * joint;
        s.ao *= (1.0 - 0.8 * joint) * (0.5 + 0.5 * smoothstep(0.0, 0.08, min(abs(radius - 4.63), abs(radius - 4.08))));
        s.rough = mix(s.rough, 0.95, joint);
        if (kind == 0 && abs(vPos.z) > 0.47 && radius > 4.69 && radius < 4.99) {
            // A sunken panel on each block, its edge a fine bright line where the metal was cut.
            float inPanel = min(radius - 4.73, 4.95 - radius);
            float edge = line(inPanel, 0.004);
            s.albedo *= mix(1.0, 0.8, step(0.0, inPanel)) + 0.5 * edge;
            s.ao *= mix(1.0, 0.85, step(0.0, inPanel));
        }
        if (kind == 2) {
            // The bore: while the gate dials, lights chase each other round it; open, it glows steadily.
            float chase = pow(0.5 + 0.5 * sin(turn * 6.2831853 * 5.0 - uTime * 7.0), 8.0);
            float strips = smoothstep(0.15, 0.25, abs(fract(turn * 252.0) - 0.5) * 2.0) * smoothstep(0.19, 0.15, abs(vPos.z));
            s.albedo *= 0.5;
            glow += vec3(0.25, 0.60, 1.0) * strips * (0.05 + 1.6 * uOpen + 2.6 * uDial * chase);
        }
    } else if (kind == 1) {
        // The band: one plate per sign, each engraved with an inlay of bright metal that catches the
        // light. On the north face the plates are mirrored so that the signs read the right way round.
        bool northFace = vAux > 0.0;
        float cell = vUv.x * 36.0, plate = floor(cell), fu = fract(cell);
        vec3 t = northFace ? -along : along;
        mapped(vec2(vUv.x * 40.0, vUv.y * 0.6), n, t, 0.0, s);
        vec4 cut = texture(uSigns, vec3(northFace ? 1.0 - fu : fu, vUv.y, plate));
        vec2 slope = cut.xy * 2.0 - 1.0;
        vec3 outward3 = vec3(outward, 0.0);
        s.n = normalize(s.n * 0.6 + n * sqrt(max(1.0 - dot(slope, slope), 0.05)) + t * slope.x + outward3 * slope.y);
        float inlay = smoothstep(0.15, 0.55, cut.a);
        s.albedo = mix(s.albedo * vec3(0.72, 0.84, 1.02) * (0.75 + 0.4 * patches), vec3(0.62, 0.64, 0.66), inlay);
        s.metal = mix(s.metal * 0.7, 1.0, inlay);
        s.rough = mix(0.75, 0.24, inlay);
        s.ao *= mix(0.55 + 0.45 * cut.b, 1.0, inlay);
        // Two fine rails run along the band's edges.
        float rails = line(vUv.y - 0.06, 0.006) + line(vUv.y - 0.94, 0.006);
        s.albedo *= 1.0 - 0.6 * rails;
        bool dialled = false;
        for (int i = 0; i < 7; ++i) dialled = dialled || uDialled[i] == int(plate);
        // The signs of the address burn amber; the others shimmer faintly while the gate is open.
        vec3 idle = vec3(0.30, 0.60, 0.85) * (0.4 * uOpen * (0.55 + 0.45 * sin(turn * 6.2831853 * 3.0 - uTime * 2.5)));
        glow += cut.a * (dialled ? vec3(3.4, 1.35, 0.30) * (0.85 + 0.15 * sin(uTime * 5.0 + plate)) : idle);
    } else if (kind == 3 || kind == 4) {
        // Housings: the ring's metal, darker on the body, worn bright on the edges of the moving V.
        triplanar(vRest, n, 0.0, 1.1, s);
        s.albedo *= vec3(0.86, 0.94, 1.08) * (0.70 + 0.45 * patches) * (kind == 3 ? 0.85 : 1.15);
        s.rough *= kind == 3 ? 1.0 : 0.75;
        s.metal = kind == 3 ? s.metal * 0.75 : s.metal;
    } else if (kind == 7) {
        // The crystal of a housing: amber glass, alight once its sign is locked; the top one flares each
        // time any sign locks.
        int h = int(vAux + 0.5);
        int k = uHousingLock[h];
        s.albedo = vec3(0.30, 0.09, 0.015);
        s.metal = 0.0; s.rough = 0.08; s.ao = 1.0; s.n = n;
        bool on = k >= 0 && k < uLocks;
        float flash = (k >= 0 && k == uLocks - 1 ? uLockFlash : 0.0) + (h == 0 ? uTopFlash : 0.0);
        float core = pow(max(dot(n, view), 0.0), 1.5);
        float facets = 0.75 + 0.25 * sin(dot(n, vec3(31.0, 17.0, 23.0)));
        glow += on ? vec3(3.6, 1.35, 0.25) * (0.55 + 0.75 * core) * facets * (0.9 + 0.1 * sin(uTime * 6.0 + float(h))) : vec3(0.12, 0.035, 0.008) * core;
        glow += vec3(5.0, 2.4, 0.8) * flash;
    } else if (kind == 8 || kind == 9) {
        triplanar(vRest, n, 1.0, 2.3, s);
        s.albedo *= 0.72 + 0.55 * patches;
        float away = length(vRest.xz);
        if (kind == 8) {
            // The steps are laid in blocks: joints round each ring of the platform and across it.
            float count = away < 3.0 ? 12.0 : away < 6.0 ? 24.0 : away < 7.5 ? 32.0 : 40.0;
            float slice = atan(vRest.z, vRest.x) / 6.2831853 * count + (away < 3.0 ? 0.5 : 0.0);
            float across = min(fract(slice), 1.0 - fract(slice)) * 6.2831853 * max(away, 0.5) / count;
            float joint = (1.0 - smoothstep(0.011, 0.011 + pixel, across)) * clamp(0.03 / pixel, 0.0, 1.0);
            joint = max(joint, (1.0 - smoothstep(0.011, 0.011 + pixel, abs(away - 3.0))) * clamp(0.03 / pixel, 0.0, 1.0) * step(0.5, n.y));
            s.albedo *= 0.86 + 0.28 * hash(vec2(floor(slice), count + floor(vRest.y * 2.6)));
            s.albedo *= 1.0 - 0.7 * joint;
            s.ao *= 1.0 - 0.6 * joint;
            s.ao *= 0.62 + 0.38 * smoothstep(0.0, 0.25, min(min(abs(away - 6.0), abs(away - 7.5)), abs(away - 9.0)) + (1.0 - n.y) * 0.3);
            if (vRest.y > 1.19 && n.y > 0.7) {
                // On the top step, a ring of dark polished stone round the gate with a metal inlay in
                // it, and nine rays of metal that point at the housings.
                float band = smoothstep(0.02, 0.0, abs(away - 5.45) - 0.28);
                s.albedo = mix(s.albedo, vec3(0.10, 0.11, 0.13), band * 0.85);
                s.rough = mix(s.rough, 0.3, band);
                float metal = line(away - 5.45, 0.035);
                float ray = line((fract(atan(vRest.x, vRest.z) / 6.2831853 * 9.0 + 0.5) - 0.5) * 6.2831853 / 9.0 * away, 0.03) * step(4.2, away) * step(away, 5.75);
                float inlay = max(metal, ray * step(abs(vRest.x), 4.6));
                s.albedo = mix(s.albedo, vec3(0.48, 0.50, 0.55), inlay);
                s.metal = mix(s.metal, 1.0, inlay);
                s.rough = mix(s.rough, 0.28, inlay);
            }
        } else if (abs(vRest.x) < 1.6 && vRest.z < -5.9 && n.y > 0.7) {
            float groove = line(fract(vRest.z / 0.42) - 0.5, 0.045);
            s.albedo *= 1.0 - 0.45 * groove;
            s.ao *= 1.0 - 0.4 * groove;
        }
    } else if (kind == 6) {
        // The ramp's deck: metal plates with raised bars across them for a footing.
        triplanar(vRest, n, 0.0, 1.0, s);
        s.albedo *= vec3(0.80, 0.88, 1.0) * (0.75 + 0.4 * patches) * (0.8 + 0.3 * streaks);
        if (n.y > 0.7) {
            float plateJoint = line(fract(vUv.y * 5.0) - 0.5, 0.004) + line(vUv.x - 0.5, 0.002);
            float bars = fract(vRest.z / 0.16);
            float bar = smoothstep(0.0, 0.1, bars) * smoothstep(0.45, 0.35, bars);
            float tilt = bars < 0.1 ? -0.5 : bars > 0.35 && bars < 0.45 ? 0.5 : 0.0;
            s.n = normalize(s.n + vec3(0.0, 0.0, tilt * visible(0.16, vRest.z)));
            s.albedo *= mix(0.7, 1.15, bar) * (1.0 - 0.6 * plateJoint);
            s.rough = mix(s.rough, s.rough * 0.7, bar);
        }
    } else if (kind == 14) {
        // Lamps in the steps and along the ramp: a dim warm light at rest, cold blue light that runs up
        // to the gate while it dials, and a steady blue while it is open.
        s.albedo = vec3(0.05); s.metal = 0.0; s.rough = 0.2; s.ao = 1.0; s.n = n;
        float run = vAux > 0.5 ? fract(-vRest.z / 6.7 - uTime * 0.9) : fract(atan(vRest.x, vRest.z) / 6.2831853 * 3.0 - uTime * 0.5);
        glow += vec3(1.6, 1.1, 0.6) * 0.12 * (0.4 + 0.6 * uNight) * (1.0 - uOpen)
              + vec3(0.35, 0.75, 1.6) * (uDial * pow(run, 6.0) * 2.5 + uOpen * 1.4);
    } else if (kind == 11) {
        // A key: a metal cap with its sign cut in the top, lit from inside.
        triplanar(vRest, n, 0.0, 0.7, s);
        s.albedo *= vec3(1.3, 1.25, 1.2) * 1.6;
        s.rough *= 0.75;
        int symbol = int(vAux + 0.5);
        bool pressed = false;
        for (int i = 0; i < 7; ++i) pressed = pressed || uKeys[i] == symbol;
        vec3 panel = vec3(0.0, 0.8823, -0.4706);
        if (dot(n, panel) > 0.9) {
            vec3 radial = vRest - uConsoleHead;
            radial = normalize(radial - panel * dot(radial, panel));
            vec3 tangent = cross(panel, radial);
            vec4 cut = texture(uSigns, vec3(0.5 + (vUv.x - 0.5) * 0.62, 0.5 + (vUv.y - 0.5) * 0.85, float(symbol)));
            vec2 slope = cut.xy * 2.0 - 1.0;
            s.n = normalize(s.n - tangent * slope.x + radial * slope.y);
            s.albedo *= mix(0.25, 1.0, cut.b);
            glow += cut.a * (pressed ? vec3(3.2, 1.3, 0.3) : vec3(0.20, 0.55, 0.75) * (0.25 + 0.35 * uNight));
        }
        if (pressed) glow += vec3(0.5, 0.2, 0.05) * 0.25;
    } else if (kind == 12) {
        // The dome: red-orange glass that wakes as the address is typed and burns while the gate is open.
        s.albedo = vec3(0.34, 0.06, 0.02);
        s.metal = 0.0; s.rough = 0.08; s.ao = 1.0; s.n = n;
        float core = pow(max(dot(n, view), 0.0), 2.0);
        float pulse = 0.75 + 0.25 * sin(uTime * (2.0 + 6.0 * uDial));
        float veins = 0.8 + 0.2 * smoothNoiseLite(vRest * 40.0);
        glow += vec3(2.4, 0.55, 0.12) * (0.04 + uDome * pulse) * (0.15 + 0.85 * core * core) * veins;
    } else {
        triplanar(vRest, n, 0.0, 1.3, s);
        s.albedo *= vec3(0.86, 0.94, 1.06) * (0.75 + 0.5 * patches) * (kind == 13 ? 0.40 : 1.0);
        if (kind == 13) s.rough = min(s.rough + 0.25, 1.0);
    }

    vec3 col = shade(s, view) + glow;
    // The lit crystals of the housings light the metal round them.
    if (kind != 7) {
        for (int k = 0; k < 8; ++k) {
            bool top = k == 7;
            if (!top && k >= uLocks) continue;
            float a = 1.5707963 - 6.2831853 * (top ? 0.0 : uLockTurn[k]);
            vec3 lamp = vec3(cos(a) * 4.95, uCentreY + sin(a) * 4.95, sign(vPos.z) * 0.70);
            vec3 to = lamp - vPos;
            float d2 = dot(to, to);
            float power = top ? 3.0 * uTopFlash : 0.35 + (k == uLocks - 1 ? 2.5 * uLockFlash : 0.0);
            power /= 1.0 + d2 * 7.0;
            col += (s.albedo * (1.0 - s.metal) + mix(vec3(0.04), s.albedo, s.metal) * 1.5) * vec3(3.0, 1.2, 0.3) * power * max(dot(s.n, normalize(to)) * 0.7 + 0.3, 0.0);
        }
    }
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// ---------------------------------------------------------------------------------------------
// The open gate.

// Noise computed rather than looked up, smooth enough to draw thin threads of light, and the
// pattern of those threads: the light that plays on the bottom of a pool.
const char* kLiquidGlsl = R"(
uint pcg(uint v) {
    uint s = v * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
float cornerValue(ivec3 p) { return float(pcg(uint(p.x) + pcg(uint(p.y) + pcg(uint(p.z)))) >> 8) / 16777216.0; }
float smoothNoise(vec3 p) {
    ivec3 i = ivec3(floor(p));
    vec3 f = fract(p);
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(mix(cornerValue(i), cornerValue(i + ivec3(1, 0, 0)), f.x), mix(cornerValue(i + ivec3(0, 1, 0)), cornerValue(i + ivec3(1, 1, 0)), f.x), f.y),
               mix(mix(cornerValue(i + ivec3(0, 0, 1)), cornerValue(i + ivec3(1, 0, 1)), f.x), mix(cornerValue(i + ivec3(0, 1, 1)), cornerValue(i + ivec3(1, 1, 1)), f.x), f.y),
               f.z);
}
// Noise of gradients: its zero level draws closed, winding curves, without the grain of a grid.
vec3 cornerSlope(ivec3 p) {
    uint h = pcg(uint(p.x) + pcg(uint(p.y) + pcg(uint(p.z))));
    return vec3(float(h & 1023u), float((h >> 10) & 1023u), float((h >> 20) & 1023u)) / 511.5 - 1.0;
}
float windingNoise(vec3 p) {
    ivec3 i = ivec3(floor(p));
    vec3 f = fract(p);
    vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float a = dot(cornerSlope(i), f), b = dot(cornerSlope(i + ivec3(1, 0, 0)), f - vec3(1, 0, 0));
    float c = dot(cornerSlope(i + ivec3(0, 1, 0)), f - vec3(0, 1, 0)), d = dot(cornerSlope(i + ivec3(1, 1, 0)), f - vec3(1, 1, 0));
    float e = dot(cornerSlope(i + ivec3(0, 0, 1)), f - vec3(0, 0, 1)), g = dot(cornerSlope(i + ivec3(1, 0, 1)), f - vec3(1, 0, 1));
    float h = dot(cornerSlope(i + ivec3(0, 1, 1)), f - vec3(0, 1, 1)), k = dot(cornerSlope(i + ivec3(1, 1, 1)), f - vec3(1, 1, 1));
    return mix(mix(mix(a, b, u.x), mix(c, d, u.x), u.y), mix(mix(e, g, u.x), mix(h, k, u.x), u.y), u.z);
}
// Threads of light: the lines along which two fields, pushed about by a third, cross zero. They are
// brightest where a line of one meets a line of the other. p.xy is the place, p.z the time.
float caustics(vec3 p) {
    vec2 push = vec2(windingNoise(p * 0.8 + 11.0), windingNoise(p * 0.8 + 23.0));
    vec2 q1 = mat2(0.80, 0.60, -0.60, 0.80) * (p.xy + push * 0.9) * 1.5;
    vec2 q2 = mat2(0.28, -0.96, 0.96, 0.28) * (p.xy - push * 0.7) * 2.7 + 5.0;
    float a = abs(windingNoise(vec3(q1, p.z))), b = abs(windingNoise(vec3(q2, p.z * 1.4 + 3.0)));
    float la = 1.0 - smoothstep(0.0, 0.085, a), lb = 1.0 - smoothstep(0.0, 0.075, b);
    return la * 0.75 + lb * 0.45 + la * lb * 1.6 + 0.22 * (exp(-a * 9.0) + exp(-b * 11.0));
}
)";

// The surface is a sheet whose points are given by their distance from the centre (0..1) and their
// angle. At rest it is a disc that ripples; during the eruption its middle is drawn out of the ring
// into a column with a swollen head, which churns, sags, then falls back.
const char* kSurfaceVs = R"(
layout(location=0) in vec2 aGrid;
uniform sampler3D uNoise;
uniform float uTime, uJet, uAge, uCentreY, uRippleAge;
uniform vec2 uRippleAt;
out vec3 vRel; out vec3 vPos; out vec3 vN; out float vS; out float vColumn;
const float kBore = 3.95;
float field(vec3 p) { return clamp((textureLod(uNoise, p, 0.0).r - 0.5) * 2.4, -0.5, 0.5); }
// Height of the waves of the pool at a point of the disc, in metres towards the south.
float waves(vec2 d, float s) {
    float r = length(d);
    float w = 0.022 * sin(dot(d, vec2(1.7, 0.9)) - uTime * 1.3) + 0.016 * sin(r * 4.2 - uTime * 2.3) + 0.05 * field(vec3(d * 0.16, uTime * 0.07));
    // What is left of the eruption: rings that run out to the rim and die down.
    float after = max(uAge - 1.9, 0.0);
    w += 0.16 * exp(-after * 0.9) * sin(r * 3.2 - after * 7.0) * step(1.9, uAge);
    // Something has just crossed: a ring spreads from where it went through.
    float front = length(d - uRippleAt) - uRippleAge * 2.4;
    w += 0.08 * exp(-uRippleAge * 1.3) * sin(front * 9.0) * exp(-front * front * 1.2);
    return w * (1.0 - smoothstep(0.86, 1.0, s));
}
vec3 sheet(float s, float phi) {
    float a = 1.0 - s;
    float column = smoothstep(0.0, 2.2, uJet);
    float b = clamp((a - 0.42) / 0.58, 0.0, 1.0);
    float rhoJet = a < 0.42 ? mix(kBore, 0.78, smoothstep(0.0, 0.42, a))
                            : (0.78 + 1.05 * pow(sin(3.14159 * min(b * 1.10, 1.0)), 1.4)) * sqrt(max(1.0 - pow(b, 6.0), 0.0));
    float rho = mix(s * kBore, rhoJet, column);
    float reach = uJet * pow(smoothstep(0.03, 1.0, a), 0.85);
    float angle = phi + column * (1.5 * a + 0.25 * sin(uTime * 2.3 + a * 7.0));
    vec3 radial = vec3(cos(angle), sin(angle), 0.0);
    vec3 p = radial * rho + vec3(0.0, 0.0, -reach);
    // The churning of the column, carried along it.
    // Billows a metre across, carried along the column, with smaller ones riding on them.
    vec3 q = vec3(p.xy * 0.085, p.z * 0.075 + uTime * 0.22);
    float n1 = field(q), n2 = field(q * 2.9 + 1.7), n3 = field(q * 7.3 + 4.1);
    float churn = column * smoothstep(0.04, 0.40, a);
    // It swells in a few uneven lobes, which roll as they advance.
    float lobes = sin(angle * 3.0 + a * 8.0 - uTime * 4.0) * 0.5 + sin(angle * 5.0 - a * 13.0 + uTime * 2.6) * 0.3;
    p += radial * (n1 * 1.5 + n2 * 0.55 + n3 * 0.16 + lobes * 0.25 * smoothstep(0.35, 0.8, a)) * churn;
    p.z += (n2 * 0.9 + n1 * 0.8 + n3 * 0.15) * churn;
    p.y -= 0.011 * reach * reach * column;
    p.z -= waves(p.xy, s) * (1.0 - column);
    return p;
}
void main() {
    float s = aGrid.x, phi = aGrid.y;
    vec3 p = sheet(s, phi);
    vec3 acrossRings = sheet(min(s + 0.008, 1.0), phi) - sheet(max(s - 0.008, 0.0), phi);
    vec3 roundRing = sheet(s, phi + 0.016) - sheet(s, phi - 0.016);
    vec3 n = cross(roundRing, acrossRings);
    vN = length(n) > 1e-7 ? normalize(n) : vec3(0.0, 0.0, -1.0);
    vPos = vec3(0.0, uCentreY, 0.0) + p;
    vRel = placed(vPos);
    vS = s;
    vColumn = smoothstep(0.0, 2.2, uJet);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kSurfaceFs = R"(
in vec3 vRel; in vec3 vPos; in vec3 vN; in float vS; in float vColumn;
uniform sampler2D uScene, uSceneDepth;
uniform vec2 uViewport;
uniform vec3 uCameraM, uCamRight, uCamUp, uSunL;
uniform float uAge, uClosing, uCentreY;
out vec4 oCol;
void main() {
    vec2 disc = vPos.xy - vec2(0.0, uCentreY);
    // Forming: the sheet closes in from the rim to the centre behind a ragged, bright front.
    float formed = clamp(uAge / 0.25, 0.0, 1.0);
    float ragged = (smoothNoise(vec3(disc * 1.6, uTime * 3.0)) - 0.5) * 0.30 * (1.0 - formed);
    float front = 1.0 - formed * 1.12 + ragged;
    if (uAge < 0.30 && vS < front) discard;
    // Closing: it thins, tears into shreds and is gone.
    float tear = smoothNoise(vec3(disc * 0.9, uTime * 0.8)) * 0.7 + smoothNoise(vec3(disc * 3.1, uTime * 1.7)) * 0.3;
    float torn = uClosing * 1.25 - 0.14;
    if (uClosing > 0.0 && tear < torn) discard;

    vec3 view = normalize(uCameraM - vPos);
    vec3 n = normalize(vN);
    if (dot(n, view) < 0.0) n = -n;
    // Small ripples, too fine for the sheet's own points.
    vec3 at = vec3(disc * 2.3, uTime * 0.6);
    float here = smoothNoise(at);
    vec3 slope = vec3(smoothNoise(at + vec3(0.06, 0.0, 0.0)) - here, smoothNoise(at + vec3(0.0, 0.06, 0.0)) - here, 0.0) / 0.06;
    vec3 wide = vec3(disc * 0.7 + 5.0, uTime * 0.25);
    float there = smoothNoise(wide);
    slope += vec3(smoothNoise(wide + vec3(0.1, 0.0, 0.0)) - there, smoothNoise(wide + vec3(0.0, 0.1, 0.0)) - there, 0.0) / 0.1 * 1.5;
    n = normalize(n + (slope - n * dot(slope, n)) * 0.085);

    float facing = max(dot(n, view), 0.0);
    float fresnel = 0.03 + 0.97 * pow(1.0 - facing, 5.0);
    // What it mirrors: the sky, the ground, the sun.
    vec3 r = reflect(-view, n);
    vec3 horizon = mix(uSky, vec3(dot(uSky, vec3(0.33))), 0.5) * 1.35 + 0.015;
    vec3 mirrored = mix(vec3(0.30, 0.28, 0.26) * (uSunColor * max(uSunL.y, 0.0) * 0.8 + uSky * 0.45), mix(horizon, uSky, smoothstep(0.0, 0.7, r.y)), smoothstep(-0.05, 0.05, r.y));
    mirrored += uSunColor * pow(max(dot(r, uSunL), 0.0), 600.0) * 30.0;
    // What it lets through: the scene behind, bent by the slope of the surface.
    vec2 uv = gl_FragCoord.xy / uViewport;
    vec2 bend = vec2(dot(n, uCamRight), dot(n, uCamUp)) * 0.07 * (1.0 + 2.0 * vColumn) / (1.0 + 0.06 * length(vRel) * 1000.0);
    vec2 bent = clamp(uv + bend, vec2(0.001), vec2(0.999));
    if (texture(uSceneDepth, bent).r > gl_FragCoord.z) bent = uv;     // never bend in what stands in front
    vec3 behind = texture(uScene, bent).rgb;

    // Its own light: a deep blue body crossed by bright threads that drift and merge, with slow rings
    // of shimmer that run out from the middle, a brighter heart, and a rim that burns where the
    // surface meets the ring.
    float fromMid = length(disc);
    float threads = caustics(vec3(disc * 0.50 + n.xy * 0.30, uTime * 0.22));
    float body = windingNoise(vec3(disc * 0.30, uTime * 0.10)) * 0.7 + 0.5;
    float rings = 0.5 + 0.5 * sin(fromMid * 5.5 - uTime * 1.8 + body * 3.0);
    vec3 light = mix(vec3(0.004, 0.045, 0.28), vec3(0.03, 0.24, 0.85), clamp(body, 0.0, 1.0)) * (0.80 + 0.40 * rings);
    light += vec3(0.30, 0.68, 1.0) * threads * 0.85 * (0.75 + 0.5 * rings);
    light += vec3(0.20, 0.45, 1.0) * exp(-fromMid * fromMid / 3.0) * 0.55;
    light += vec3(0.45, 0.80, 1.0) * smoothstep(0.90, 1.0, vS) * (1.3 + 0.3 * sin(uTime * 3.0 + atan(disc.y, disc.x) * 5.0));
    light += vec3(0.35, 0.65, 1.0) * pow(1.0 - facing, 3.0) * 0.7;
    // The eruption is a body of that light, bright and blue where it is smooth, white-hot where it
    // churns; its edges glow with what passes through them.
    float foam = smoothstep(0.30, 0.85, windingNoise(vPos * 1.1 + vec3(0.0, 0.0, uTime * 2.4)) * 0.9 + windingNoise(vPos * 3.7 - vec3(0.0, uTime * 1.6, 0.0)) * 0.5 + 0.45);
    vec3 froth = vec3(0.62, 0.84, 1.0) * (uSunColor * (0.20 + 0.45 * max(dot(n, uSunL), 0.0)) + uSky * 0.30 + 0.7);
    vec3 swell = light * 1.7 + vec3(0.20, 0.55, 1.0) * pow(1.0 - facing, 2.0) * 2.4 + vec3(0.05, 0.25, 0.90) * 0.5;
    light = mix(light, mix(swell, froth * 1.25, foam * 0.45), vColumn);
    float through = mix(0.10, 0.22, vColumn) * (1.0 - fresnel);
    vec3 col = behind * through * vec3(0.55, 0.85, 1.0) + light * (1.0 - through) + mirrored * fresnel;
    col += vec3(1.4, 1.8, 2.2) * (exp(-pow((vS - front) * 12.0, 2.0)) * step(uAge, 0.30) * 2.0 + exp(-pow((uAge - 0.27) / 0.08, 2.0)) * 1.2);
    col += vec3(0.9, 1.3, 1.8) * (1.0 - smoothstep(0.0, 0.10, tear - torn)) * step(0.001, uClosing) * 2.0;
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// The light of the open gate on the scene around it, added over the finished picture: every point
// in sight is found again from the depth buffer and lit from the surface, or from the column while
// it erupts, through the moving threads of the pool.
const char* kLightVs = R"(#version 450 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
})";
const char* kLightFs = R"(
uniform sampler2D uScene, uSceneDepth;
uniform vec2 uViewport, uProj;        // uProj: the projection's scale along x and y
uniform vec3 uCameraM, uCamRight, uCamUp, uCamFwd;
uniform float uNearM, uGlow, uJet, uCentreY, uTime;
out vec4 oCol;
void main() {
    vec2 uv = gl_FragCoord.xy / uViewport;
    float depth = texture(uSceneDepth, uv).r;
    if (depth <= 0.0) discard;
    float ahead = uNearM / depth;
    if (ahead > 260.0) discard;
    vec2 ndc = uv * 2.0 - 1.0;
    vec3 pos = uCameraM + uCamRight * (ndc.x * ahead / uProj.x) + uCamUp * (ndc.y * ahead / uProj.y) + uCamFwd * ahead;
    // The nearest point of the light: the middle of the surface, or the axis of the column.
    vec3 centre = vec3(0.0, uCentreY, 0.0);
    vec3 source = centre + vec3(0.0, 0.0, -clamp(-(pos.z), 0.0, max(uJet, 0.0)));
    vec3 to = source - pos;
    float d2 = dot(to, to);
    vec3 n = normalize(cross(dFdx(pos), dFdy(pos)));
    if (dot(n, uCameraM - pos) < 0.0) n = -n;
    float facing = clamp(dot(n, normalize(to)) * 0.75 + 0.25, 0.0, 1.0);
    float power = uGlow * 70.0 / (d2 + 12.0) * (1.0 - smoothstep(60.0, 110.0, sqrt(d2)));
    float threads = caustics(vec3(pos.x * 0.30, pos.z * 0.30 + pos.y * 0.22, uTime * 0.30));
    // The colour of what is lit is guessed from the picture: its hue, at a middling brightness.
    vec3 scene = texture(uScene, uv).rgb;
    float luma = dot(scene, vec3(0.3, 0.5, 0.2));
    vec3 albedo = clamp(scene / (luma + 0.06) * 0.26, 0.03, 0.7);
    oCol = vec4(albedo * vec3(0.32, 0.62, 1.0) * power * facing * (0.5 + 0.9 * threads), 1.0);
})";

// Drops thrown off by the eruption: each is born on the column, flies out and falls.
const char* kSprayVs = R"(
uniform float uAge, uCentreY, uPointScale;
out float vFade;
float rnd(uint n) {
    n = n * 747796405u + 2891336453u;
    n = ((n >> ((n >> 28u) + 4u)) ^ n) * 277803737u;
    return float(((n >> 22u) ^ n) >> 8) / 16777216.0;
}
void main() {
    uint id = uint(gl_VertexID) * 8u;
    float born = 0.27 + 0.50 * rnd(id), life = 0.5 + 1.0 * rnd(id + 1u);
    float t = uAge - born;
    if (t < 0.0 || t > life) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); gl_PointSize = 1.0; vFade = 0.0; return; }
    float angle = 6.2831853 * rnd(id + 2u);
    vec3 radial = vec3(cos(angle), sin(angle), 0.0);
    // The column is as long, when the drop is born, as it has had time to grow.
    float grown = clamp((born - 0.25) / 0.35, 0.0, 1.0);
    vec3 start = radial * (0.5 + 1.1 * rnd(id + 3u)) + vec3(0.0, 0.0, -(0.6 + 6.5 * rnd(id + 4u)) * grown);
    vec3 velocity = radial * (1.0 + 4.5 * rnd(id + 5u)) + vec3(0.0, 1.5, -(1.0 + 7.0 * rnd(id + 6u)));
    vec3 p = vec3(0.0, uCentreY, 0.0) + start + velocity * t + vec3(0.0, -4.9, 0.0) * t * t;
    vec3 rel = placed(p);
    gl_Position = uViewProj * vec4(rel, 1.0);
    vFade = 1.0 - t / life;
    gl_PointSize = clamp((0.035 + 0.07 * rnd(id + 7u)) * uPointScale / max(gl_Position.w * 1000.0, 0.3), 1.0, 48.0);
})";
const char* kSprayFs = R"(#version 450 core
in float vFade;
out vec4 oCol;
void main() {
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float soft = max(1.0 - dot(p, p), 0.0);
    oCol = vec4(vec3(0.45, 0.78, 1.0) * soft * soft * vFade * 1.8, 1.0);
})";

constexpr int kSheetRings = 160, kSheetSectors = 288, kSprayDrops = 3000;

// The gate camera's axes in the site's own axes, taken back from the projection.
struct CameraAxes {
    dvec3 right, up, fwd;
    double scaleX, scaleY, nearM;
};
CameraAxes cameraAxes(const SiteView& view) {
    const float* m = view.viewProj.m;
    const dvec3 r(m[0], m[4], m[8]), u(m[1], m[5], m[9]), f(m[3], m[7], m[11]);
    auto local = [&](const dvec3& v) { return dvec3(dot(v, view.east), dot(v, view.up), dot(v, view.north)); };
    return {local(normalize(r)), local(normalize(u)), local(normalize(f)), length(r), length(u), double(m[14]) * 1000.0};
}

}  // namespace

GateRenderer::GateRenderer() {
    const std::string version = "#version 450 core\n";
    solidProgram_ = siteProgram("gate", kSolidVs, kSolidFs);
    surfaceProgram_ = makeProgram("gate surface", (version + kSitePlacementGlsl + kSurfaceVs).c_str(),
                                  (version + kSiteLightingGlsl + kLiquidGlsl + kSurfaceFs).c_str());
    lightProgram_ = makeProgram("gate light", kLightVs, (version + kLiquidGlsl + kLightFs).c_str());
    sprayProgram_ = makeProgram("gate spray", (version + kSitePlacementGlsl + kSprayVs).c_str(), kSprayFs);
    noise_ = makeNoiseTexture3D();
    textures_ = makeGateTextures();

    const std::vector<GateVertex> gate = buildGate();
    solidCount_ = GLsizei(gate.size());
    glGenVertexArrays(1, &solidVao_);
    glGenBuffers(1, &solidVbo_);
    glBindVertexArray(solidVao_);
    glBindBuffer(GL_ARRAY_BUFFER, solidVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(gate.size() * sizeof(GateVertex)), gate.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, px)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, nx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, u)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, kind)));

    // The sheet of the open gate: rings from the centre to the rim, cut in sectors.
    std::vector<float> sheet;
    sheet.reserve(size_t(kSheetRings) * kSheetSectors * 12);
    for (int i = 0; i < kSheetRings; ++i)
        for (int j = 0; j < kSheetSectors; ++j) {
            const float s0 = float(i) / kSheetRings, s1 = float(i + 1) / kSheetRings;
            const float a0 = float(2 * kPi * j / kSheetSectors), a1 = float(2 * kPi * (j + 1) / kSheetSectors);
            sheet.insert(sheet.end(), {s0, a0, s1, a0, s1, a1, s0, a0, s1, a1, s0, a1});
        }
    surfaceCount_ = GLsizei(sheet.size() / 2);
    glGenVertexArrays(1, &surfaceVao_);
    glGenBuffers(1, &surfaceVbo_);
    glBindVertexArray(surfaceVao_);
    glBindBuffer(GL_ARRAY_BUFFER, surfaceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(sheet.size() * sizeof(float)), sheet.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glGenVertexArrays(1, &emptyVao_);
    glBindVertexArray(0);
    glGenFramebuffers(1, &copyFbo_);
}

GateRenderer::~GateRenderer() {
    for (GLuint b : {solidVbo_, surfaceVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {solidVao_, surfaceVao_, emptyVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {solidProgram_, surfaceProgram_, lightProgram_, sprayProgram_}) glDeleteProgram(p);
    for (GLuint t : {noise_, textures_.albedo, textures_.normal, textures_.signs, copyColor_, copyDepth_}) glDeleteTextures(1, &t);
    glDeleteFramebuffers(1, &copyFbo_);
}

// The band is heavy: it follows the dialling with a little lag and overshoot, as a mass on a spring,
// and shudders slightly while it grinds round.
double GateRenderer::bandShown(const SiteView& view) {
    const double dt = view.time - lastTime_;
    lastTime_ = view.time;
    double jump = view.bandTurn - lastTarget_;
    jump -= std::round(jump);
    lastTarget_ = view.bandTurn;
    if (!bandStarted_ || dt < 0 || dt > 0.5) {
        bandStarted_ = true;
        target_ = shown_ = view.bandTurn;
        speed_ = 0;
        return view.bandTurn;
    }
    if (dt <= 0) return shown_ + grind_;
    const double targetSpeed = jump / dt, omega = 18.0, damping = 0.35;
    const int steps = int(std::ceil(dt / 0.004));
    const double h = dt / steps;
    for (int i = 0; i < steps; ++i) {
        target_ += jump / steps;
        speed_ += (omega * omega * (target_ - shown_) + 2 * damping * omega * (targetSpeed - speed_)) * h;
        shown_ += speed_ * h;
    }
    if (std::fabs(shown_ - target_) > 0.02) shown_ = target_, speed_ = targetSpeed;
    // Keep the numbers small.
    const double whole = std::floor(target_);
    target_ -= whole;
    shown_ -= whole;
    const double t = view.time;
    grind_ = std::min(std::fabs(speed_), 1.0) * 0.0012 * (0.6 * std::sin(t * 53.0) + 0.4 * std::sin(t * 91.7 + 1.3));
    return shown_ + grind_;
}

void GateRenderer::draw(const SiteView& view) {
    const double band = bandShown(view);
    // How far each housing's V has come down: a little for the side housings as they hold their sign,
    // and all the way for the top one, which comes down on each sign as it locks.
    float chevronMove[kGateHousings] = {};
    int housingLock[kGateHousings];
    float lockTurn[kGateLength];
    for (int h = 0; h < kGateHousings; ++h) housingLock[h] = -1;
    for (int k = 0; k < kGateLength; ++k) {
        housingLock[gateLockHousing(k)] = k;
        lockTurn[k] = float(gateLockTurn(k));
        chevronMove[gateLockHousing(k)] = 0.05f * view.lockMove[k];
    }
    const int current = view.locks - 1;
    float top = 0.22f * view.lockMove[kGateLength - 1];
    if (current >= 0 && current < kGateLength - 1) top = std::max(top, 0.22f * std::clamp((view.lockMove[current] - 0.3f) / 0.7f, 0.0f, 1.0f));
    chevronMove[gateLockHousing(kGateLength - 1)] = top;
    const double topFlash = current >= 0 && current < kGateLength - 1 ? 0.6 * view.lockFlash : 0.0;

    setSiteCommon(solidProgram_, view, noise_);
    glUniform1fv(glGetUniformLocation(solidProgram_, "uChevronMove"), kGateHousings, chevronMove);
    glUniform1iv(glGetUniformLocation(solidProgram_, "uHousingLock"), kGateHousings, housingLock);
    glUniform1fv(glGetUniformLocation(solidProgram_, "uLockTurn"), kGateLength, lockTurn);
    setFloat(solidProgram_, "uTopFlash", topFlash);
    setFloat(solidProgram_, "uHousingHalf", kHousingHalfTurn);
    setVec3(solidProgram_, "uConsoleHead", dvec3(0, 1.10, -kConsoleDistanceM));
    setInt(solidProgram_, "uLocks", view.locks);
    setFloat(solidProgram_, "uOpen", view.gateOpen * (1.0 - view.gateClosing));
    setFloat(solidProgram_, "uDial", view.dial);
    setFloat(solidProgram_, "uLockFlash", view.lockFlash);
    setFloat(solidProgram_, "uDome", view.dome);
    setFloat(solidProgram_, "uBandTurn", band - std::floor(band));
    setFloat(solidProgram_, "uCentreY", kGateCentreHeightM);
    setVec3(solidProgram_, "uCameraM", view.cameraM);
    glUniform1iv(glGetUniformLocation(solidProgram_, "uDialled"), kGateLength, view.dialled);
    glUniform1iv(glGetUniformLocation(solidProgram_, "uKeys"), kGateLength, view.keys);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, textures_.albedo);
    setInt(solidProgram_, "uAlbedo", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, textures_.normal);
    setInt(solidProgram_, "uNormalMap", 2);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D_ARRAY, textures_.signs);
    setInt(solidProgram_, "uSigns", 3);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(solidVao_);
    glDrawArrays(GL_TRIANGLES, 0, solidCount_);
    glBindVertexArray(0);
}

// Copies the bound framebuffer's colour and depth, so that the gate's shaders can read the scene they
// are drawing over.
void GateRenderer::copyScene(int width, int height) {
    GLint target = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    if (width != copyW_ || height != copyH_) {
        glDeleteTextures(1, &copyColor_);
        glDeleteTextures(1, &copyDepth_);
        glGenTextures(1, &copyColor_);
        glBindTexture(GL_TEXTURE_2D, copyColor_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA16F, width, height);
        glGenTextures(1, &copyDepth_);
        glBindTexture(GL_TEXTURE_2D, copyDepth_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, width, height);
        for (GLuint t : {copyColor_, copyDepth_}) {
            glBindTexture(GL_TEXTURE_2D, t);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, t == copyColor_ ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, t == copyColor_ ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, copyFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copyColor_, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, copyDepth_, 0);
        copyW_ = width;
        copyH_ = height;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(target));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, copyFbo_);
    glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
}

void GateRenderer::drawSurface(const SiteView& view) {
    // The open surface is light and water, not a wall: it casts no shadow of the sun.
    if (view.gateOpen <= 0.001 || sunShadowState().drawing) return;
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    const int width = viewport[2], height = viewport[3];
    const CameraAxes cam = cameraAxes(view);
    const double age = std::min(view.gateAge, 1000.0), jet = gateJetLengthM(age);
    // The eruption throws far more light than the pool at rest.
    const double glow = view.gateOpen * (1.0 - view.gateClosing) * (1.0 + 3.5 * std::exp(-std::pow((age - 0.65) / 0.45, 2.0)));
    const dvec3 sunL(dot(view.sunDir, view.east), dot(view.sunDir, view.up), dot(view.sunDir, view.north));
    auto sceneTextures = [&](GLuint prog) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, copyColor_);
        setInt(prog, "uScene", 1);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, copyDepth_);
        setInt(prog, "uSceneDepth", 2);
        glActiveTexture(GL_TEXTURE0);
        glUniform2f(glGetUniformLocation(prog, "uViewport"), float(width), float(height));
        setVec3(prog, "uCameraM", view.cameraM);
        setVec3(prog, "uCamRight", cam.right);
        setVec3(prog, "uCamUp", cam.up);
        setFloat(prog, "uCentreY", kGateCentreHeightM);
    };

    // Its light on the scene, added to the picture.
    copyScene(width, height);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(lightProgram_);
    sceneTextures(lightProgram_);
    setVec3(lightProgram_, "uCamFwd", cam.fwd);
    glUniform2f(glGetUniformLocation(lightProgram_, "uProj"), float(cam.scaleX), float(cam.scaleY));
    setFloat(lightProgram_, "uNearM", cam.nearM);
    setFloat(lightProgram_, "uGlow", glow);
    setFloat(lightProgram_, "uJet", jet);
    setFloat(lightProgram_, "uTime", std::fmod(view.time, 3600.0));
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);

    // The surface, which bends the scene as it now is.
    copyScene(width, height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    setSiteCommon(surfaceProgram_, view, noise_);
    sceneTextures(surfaceProgram_);
    setVec3(surfaceProgram_, "uSunL", sunL);
    setFloat(surfaceProgram_, "uAge", age);
    setFloat(surfaceProgram_, "uJet", jet);
    setFloat(surfaceProgram_, "uClosing", view.gateClosing);
    setFloat(surfaceProgram_, "uRippleAge", std::min(view.rippleAge, 60.0));
    glUniform2f(glGetUniformLocation(surfaceProgram_, "uRippleAt"), view.rippleAt[0], view.rippleAt[1]);
    glBindVertexArray(surfaceVao_);
    glDrawArrays(GL_TRIANGLES, 0, surfaceCount_);

    // The spray of the eruption: light, added, behind whatever stands in front.
    if (age < 2.4) {
        glEnable(GL_PROGRAM_POINT_SIZE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glDepthMask(GL_FALSE);
        setSiteCommon(sprayProgram_, view, noise_);
        setFloat(sprayProgram_, "uAge", age);
        setFloat(sprayProgram_, "uCentreY", kGateCentreHeightM);
        setFloat(sprayProgram_, "uPointScale", cam.scaleY * height * 0.5);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_POINTS, 0, kSprayDrops);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }
    glBindVertexArray(0);
}

}  // namespace wx
