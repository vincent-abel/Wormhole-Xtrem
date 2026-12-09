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
constexpr float kRing = 0, kBand = 1, kTrack = 2, kLockBody = 3, kJawLeft = 4, kJawRight = 5, kPointer = 6, kLens = 7, kSteps = 8, kStone = 9,
                kAlloy = 10, kKey = 11, kDome = 12, kPlate = 13;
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
                 bool closed = false) {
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
                const double a0 = 2 * kPi * s / segments, a1 = 2 * kPi * (s + 1) / segments;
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

// The ring's section, from the bore to the outer face, on one side of its middle plane: {distance
// from the axis, distance from the middle plane}. The band of signs turns in the recess between
// 4.05 and 4.63 m.
const ProfilePoint kRingSection[] = {{3.95, 0.200, false}, {3.965, 0.245, true}, {4.005, 0.275, true}, {4.05, 0.285, false}, {4.05, 0.265, false},
                                     {4.63, 0.265, false}, {4.63, 0.395, false}, {4.642, 0.420, true}, {4.668, 0.432, true}, {4.94, 0.432, false},
                                     {4.985, 0.420, true}, {5.030, 0.385, true}, {5.05, 0.330, false}, {5.05, 0.130, false}, {5.035, 0.105, true},
                                     {5.012, 0.090, true}, {5.012, 0.000, false}};

std::vector<GateVertex> buildGate() {
    Builder b;
    const dvec3 east(1, 0, 0), up(0, 1, 0), north(0, 0, 1);
    const dvec3 centre(0, kGateCentreHeightM, 0);

    // The platform: three round steps with eased edges, turned round the vertical.
    const Frame ground{{0, 0, 0}, east, north, up};
    b.revolve(ground,
              {{9.0, -1.0}, {9.0, 0.36}, {8.985, 0.39, true}, {8.955, 0.40}, {7.5, 0.40}, {7.5, 0.76}, {7.485, 0.79, true}, {7.455, 0.80},
               {6.0, 0.80}, {6.0, 1.16}, {5.985, 1.19, true}, {5.955, 1.20}, {0.0, 1.20}},
              256, kSteps, 0, 1, 1);
    // The ramp that climbs the steps from the south, between two kerbs.
    {
        const double z0 = -12.6, z1 = -5.9, top = kGatePlatformM;
        const dvec3 deck[4] = {{-1.6, 0, z0}, {1.6, 0, z0}, {1.6, top, z1}, {-1.6, top, z1}};
        b.slab(deck, -0.4, kStone);
        for (double side : {-1.0, 1.0}) {
            const double xa = side * 1.6, xb = side * 1.82;
            const dvec3 kerb[4] = {{std::min(xa, xb), 0.16, z0}, {std::max(xa, xb), 0.16, z0}, {std::max(xa, xb), top + 0.16, z1}, {std::min(xa, xb), top + 0.16, z1}};
            b.slab(kerb, -0.4, kStone);
        }
    }
    // Two stone blocks hold the foot of the ring, and a metal sill bridges its opening.
    for (double side : {-1.0, 1.0}) {
        b.chamferBox({{side * 3.55, 1.72, 0}, east, up, north}, {0.78, 0.56, 0.86}, 0.06, kStone, 0);
        b.chamferBox({{side * 3.85, 2.48, 0}, east, up, north}, {0.50, 0.24, 0.70}, 0.05, kStone, 0);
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
        const Edge edges[] = {{4.07, 0.265, 4.07, 0.305}, {4.07, 0.305, 4.09, 0.325}, {4.09, 0.325, 4.60, 0.325}, {4.60, 0.325, 4.62, 0.305}, {4.62, 0.305, 4.62, 0.265}};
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
                auto v = [&](double r) { return (r - 4.09) / (4.60 - 4.09); };
                double t0, t1;
                const dvec3 p00 = at(e.r0, e.h0, s, t0), p01 = at(e.r0, e.h0, s + 1, t1), p11 = at(e.r1, e.h1, s + 1, t1), p10 = at(e.r1, e.h1, s, t0);
                b.push(p00, nrm(s), t0, v(e.r0), kBand, float(face)); b.push(p01, nrm(s + 1), t1, v(e.r0), kBand, float(face)); b.push(p11, nrm(s + 1), t1, v(e.r1), kBand, float(face));
                b.push(p00, nrm(s), t0, v(e.r0), kBand, float(face)); b.push(p11, nrm(s + 1), t1, v(e.r1), kBand, float(face)); b.push(p10, nrm(s), t0, v(e.r1), kBand, float(face));
            }
        }
    }
    // Round-headed bolts on the outer rim of both faces, except under the locks.
    for (int i = 0; i < 84; ++i) {
        const double turn = (i + 0.5) / 84.0;
        const double toLock = std::fabs(turn * kGateLength - std::round(turn * kGateLength)) / kGateLength;
        if (toLock < 0.021) continue;
        const double a = kPi / 2 - 2 * kPi * turn;
        const dvec3 out(std::cos(a), std::sin(a), 0), along(std::sin(a), -std::cos(a), 0);
        for (double face : {-1.0, 1.0}) b.cap({centre + out * 4.81 + north * (face * 0.432), along, out * face, north * face}, 0.05, 1.25, kAlloy, 0, 6, 16);
    }
    // The seven locks. Each is a housing that straddles the rim, with a lens on both faces, two jaws
    // that close on the sign under it and a pointer that comes down on it.
    for (int k = 0; k < kGateLength; ++k) {
        const double a = kPi / 2 - 2 * kPi * gateLockTurn(k);
        const dvec3 out(std::cos(a), std::sin(a), 0), along(std::sin(a), -std::cos(a), 0);
        const float lock = float(k);
        b.chamferBox({centre + out * 5.02, along, out, north}, {0.46, 0.32, 0.50}, 0.05, kLockBody, lock);
        b.chamferBox({centre + out * 5.39, along, out, north}, {0.30, 0.07, 0.36}, 0.03, kLockBody, lock);
        for (double sx : {-1.0, 1.0}) b.chamferBox({centre + out * 5.02 + along * (sx * 0.49), along, out, north}, {0.04, 0.22, 0.40}, 0.018, kAlloy, 0);
        for (double face : {-1.0, 1.0}) {
            const Frame onFace{centre + out * 5.02 + north * (face * 0.50), along, out * face, north * face};
            b.cap(onFace, 0.19, 1.05, kLens, lock, 14, 40);
            b.revolve(onFace, {{0.165, 0.0}, {0.235, 0.0}, {0.235, 0.034, true}, {0.212, 0.052, true}, {0.186, 0.052, true}, {0.165, 0.030}}, 48, kAlloy, 0, 1, 1);
            for (double sx : {-1.0, 1.0})
                b.chamferBox({centre + out * 4.40 + along * (sx * 0.42) + north * (face * 0.405), along, out, north}, {0.075, 0.30, 0.08}, 0.02,
                             sx < 0 ? kJawLeft : kJawRight, lock);
            b.chamferBox({centre + out * 4.665 + north * (face * 0.43), along, out, north}, {0.10, 0.075, 0.07}, 0.02, kPointer, lock);
        }
    }

    // The console: a stone pedestal that carries a slanted metal head. On the head, the 36 keys in
    // two blocks of three columns, and between them the dome that sets the gate off.
    {
        const double z = -kConsoleDistanceM;
        b.revolve({{0, 0, z}, east, north, up},
                  {{0.60, -0.3}, {0.60, 0.05}, {0.585, 0.085, true}, {0.55, 0.10}, {0.42, 0.11}, {0.37, 0.14, true}, {0.33, 0.22, true}, {0.265, 0.78, true},
                   {0.270, 0.84, true}, {0.30, 0.90, true}, {0.30, 0.93}, {0.0, 0.93}},
                  72, kStone, 0, 1, 1);
        const dvec3 slope(0, std::sin(kPanelTilt), std::cos(kPanelTilt)), normal(0, std::cos(kPanelTilt), -std::sin(kPanelTilt));
        const dvec3 head(0, 1.10, z);
        b.chamferBox({head, east, normal, slope}, {0.74, 0.07, 0.52}, 0.025, kAlloy, 0);
        b.chamferBox({head + normal * 0.072, east, normal, slope}, {0.68, 0.006, 0.46}, 0.004, kPlate, 0);
        for (int symbol = 0; symbol < kGateSymbols; ++symbol) {
            const int block = symbol / 18, col = symbol % 18 % 3, row = symbol % 18 / 3;
            const double x = (block == 0 ? -0.53 : 0.27) + col * 0.13, along = (2.5 - row) * 0.13;
            b.chamferBox({head + east * x + slope * along + normal * 0.094, east, normal, slope}, {0.054, 0.018, 0.054}, 0.009, kKey, float(symbol), true);
        }
        const Frame dome{head + normal * 0.076, east, slope, normal};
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
uniform float uLockMove[7];
uniform int uKeys[7];
uniform vec3 uSunDir;
out vec3 vRel; out vec3 vPos; out vec3 vRest; out vec3 vNormal; out vec3 vSun; out vec2 vUv;
flat out float vKind; flat out float vAux;
void main() {
    vec3 p = aPos, n = aNormal;
    int kind = int(aKind.x + 0.5);
    if (kind == 1) {
        // The band of signs turns round the gate's axis, clockwise seen from the south.
        float a = -6.2831853 * uBandTurn, c = cos(a), s = sin(a);
        vec2 d = p.xy - vec2(0.0, uCentreY);
        p.xy = vec2(0.0, uCentreY) + vec2(d.x * c - d.y * s, d.x * s + d.y * c);
        n.xy = vec2(n.x * c - n.y * s, n.x * s + n.y * c);
    }
    if (kind >= 4 && kind <= 6) {
        // A lock closing: its jaws come together and its pointer comes down on the sign.
        int k = int(aKind.y + 0.5);
        float a = 1.5707963 - 6.2831853 * float(k) / 7.0;
        vec2 outward = vec2(cos(a), sin(a)), along = vec2(sin(a), -cos(a));
        float m = uLockMove[k];
        if (kind == 4) p.xy += along * 0.17 * m;
        if (kind == 5) p.xy -= along * 0.17 * m;
        if (kind == 6) p.xy -= outward * 0.075 * m;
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
uniform float uOpen, uDial, uLockFlash, uDome, uCentreY;
out vec4 oCol;
const float kPi = 3.14159265;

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

    Surface s;
    vec3 glow = vec3(0.0);
    if (kind == 0 || kind == 2) {
        mapped(vUv, n, along, 0.0, s);
        // The ring is cast in seven pieces: a joint half-way between each pair of locks. Dust gathers
        // at the foot of the rim, where the band turns.
        float piece = fract(turn * 7.0 + 0.5);
        float pixel = length(fwidth(vRest)) + 1e-4;
        float joint = (1.0 - smoothstep(0.007, 0.007 + pixel, min(piece, 1.0 - piece) / 7.0 * 6.2831853 * radius)) * clamp(0.03 / pixel, 0.0, 1.0);
        s.albedo *= 1.0 - 0.75 * joint;
        s.ao *= (1.0 - 0.7 * joint) * (0.55 + 0.45 * smoothstep(0.0, 0.10, abs(radius - 4.63)));
        s.rough = mix(s.rough, 0.9, joint);
        s.albedo *= 0.75 + 0.5 * patches;
        if (kind == 2) {
            // The bore: while the gate dials, lights chase each other round it; open, it glows steadily.
            float chase = pow(0.5 + 0.5 * sin(turn * 6.2831853 * 5.0 - uTime * 7.0), 8.0);
            float strips = smoothstep(0.15, 0.25, abs(fract(turn * 252.0) - 0.5) * 2.0) * smoothstep(0.19, 0.15, abs(vPos.z));
            s.albedo *= 0.5;
            glow += vec3(0.25, 0.60, 1.0) * strips * (0.05 + 2.2 * uOpen + 2.6 * uDial * chase);
        }
    } else if (kind == 1) {
        // The band: one plate per sign, each cut in relief. On the north face the plates are mirrored
        // so that the signs read the right way round from there too.
        bool northFace = vAux > 0.0;
        float cell = vUv.x * 36.0, plate = floor(cell), fu = fract(cell);
        vec3 t = northFace ? -along : along;
        mapped(vec2(vUv.x * 40.0, vUv.y * 0.6), n, t, 0.0, s);
        vec4 cut = texture(uSigns, vec3(northFace ? 1.0 - fu : fu, vUv.y, plate));
        vec2 slope = cut.xy * 2.0 - 1.0;
        vec3 outward3 = vec3(outward, 0.0);
        s.n = normalize(s.n * 0.6 + n * sqrt(max(1.0 - dot(slope, slope), 0.05)) + t * slope.x + outward3 * slope.y);
        s.albedo = s.albedo * vec3(0.80, 0.92, 1.10) * (0.9 + 0.4 * patches) * mix(0.30, 1.0, cut.b);
        s.rough = mix(0.85, s.rough * 0.8, cut.b);
        s.ao *= 0.45 + 0.55 * cut.b;
        bool dialled = false;
        for (int i = 0; i < 7; ++i) dialled = dialled || uDialled[i] == int(plate);
        // The cuts of the address burn amber; the others glimmer, and shimmer while the gate is open.
        vec3 idle = vec3(0.30, 0.60, 0.85) * (0.035 + 0.5 * uOpen * (0.55 + 0.45 * sin(turn * 6.2831853 * 3.0 - uTime * 2.5)));
        glow += cut.a * (dialled ? vec3(3.4, 1.35, 0.30) * (0.85 + 0.15 * sin(uTime * 5.0 + plate)) : idle);
    } else if (kind >= 3 && kind <= 6) {
        // Locks: a warmer alloy than the ring, worn bright on the edges of the moving parts.
        triplanar(vRest, n, 0.0, 1.1, s);
        s.albedo *= vec3(1.22, 1.04, 0.84) * (0.75 + 0.4 * patches) * (kind == 3 ? 0.9 : 1.05);
        s.rough *= kind == 3 ? 1.0 : 0.8;
    } else if (kind == 7) {
        // Lens of a lock: dark amber glass, alight once its sign is locked.
        int k = int(vAux + 0.5);
        s.albedo = vec3(0.20, 0.06, 0.015);
        s.metal = 0.0; s.rough = 0.12; s.ao = 1.0; s.n = n;
        bool on = k < uLocks;
        float flash = k == uLocks - 1 ? uLockFlash : 0.0;
        float core = pow(max(dot(n, view), 0.0), 1.5);
        glow += on ? vec3(3.4, 1.25, 0.28) * (0.55 + 0.75 * core) * (0.88 + 0.12 * sin(uTime * 6.0 + float(k))) + vec3(6.0, 4.5, 3.0) * flash
                   : vec3(0.10, 0.03, 0.008) * core;
    } else if (kind == 8 || kind == 9) {
        triplanar(vRest, n, 1.0, 2.3, s);
        s.albedo *= 0.72 + 0.55 * patches;
        float away = length(vRest.xz);
        if (kind == 8) {
            // The steps are laid in blocks: joints round each ring of the platform and across it.
            float count = away < 3.0 ? 12.0 : away < 6.0 ? 24.0 : away < 7.5 ? 32.0 : 40.0;
            float slice = atan(vRest.z, vRest.x) / 6.2831853 * count + (away < 3.0 ? 0.5 : 0.0);
            // A joint is 2 cm wide; it fades once that is less than a pixel.
            float pixel = length(fwidth(vRest)) + 1e-4;
            float across = min(fract(slice), 1.0 - fract(slice)) * 6.2831853 * max(away, 0.5) / count;
            float joint = (1.0 - smoothstep(0.011, 0.011 + pixel, across)) * clamp(0.03 / pixel, 0.0, 1.0);
            joint = max(joint, (1.0 - smoothstep(0.011, 0.011 + pixel, abs(away - 3.0))) * clamp(0.03 / pixel, 0.0, 1.0) * step(0.5, n.y));
            // Each block has its own tone.
            s.albedo *= 0.86 + 0.28 * hash(vec2(floor(slice), count + floor(vRest.y * 2.6)));
            s.albedo *= 1.0 - 0.7 * joint;
            s.ao *= 1.0 - 0.6 * joint;
            // Dirt at the foot of each riser.
            s.ao *= 0.62 + 0.38 * smoothstep(0.0, 0.25, min(min(abs(away - 6.0), abs(away - 7.5)), abs(away - 9.0)) + (1.0 - n.y) * 0.3);
        } else if (abs(vRest.x) < 1.6 && vRest.z < -5.9 && n.y > 0.7) {
            // The ramp's deck is cut with grooves across, to keep a footing.
            float groove = line(fract(vRest.z / 0.42) - 0.5, 0.045);
            s.albedo *= 1.0 - 0.45 * groove;
            s.ao *= 1.0 - 0.4 * groove;
        }
    } else if (kind == 11) {
        // A key: a metal cap with its sign cut in the top, lit from inside.
        triplanar(vRest, n, 0.0, 0.7, s);
        s.albedo *= vec3(1.3, 1.25, 1.2) * 1.6;
        s.rough *= 0.75;
        int symbol = int(vAux + 0.5);
        bool pressed = false;
        for (int i = 0; i < 7; ++i) pressed = pressed || uKeys[i] == symbol;
        if (dot(n, vec3(0.0, 0.8823, -0.4706)) > 0.9) {
            vec4 cut = texture(uSigns, vec3(0.5 + (vUv.x - 0.5) * 0.52, 0.5 + (vUv.y - 0.5) * 0.78, float(symbol)));
            vec2 slope = cut.xy * 2.0 - 1.0;
            s.n = normalize(s.n + vec3(slope.x, slope.y * 0.4706, slope.y * 0.8823));
            s.albedo *= mix(0.25, 1.0, cut.b);
            glow += cut.a * (pressed ? vec3(3.2, 1.3, 0.3) : vec3(0.20, 0.55, 0.75) * (0.25 + 0.35 * uNight));
        }
        if (pressed) glow += vec3(0.5, 0.2, 0.05) * 0.25;
    } else if (kind == 12) {
        // The dome: red glass that wakes as the address is typed and burns while the gate is open.
        s.albedo = vec3(0.30, 0.035, 0.02);
        s.metal = 0.0; s.rough = 0.10; s.ao = 1.0; s.n = n;
        float core = pow(max(dot(n, view), 0.0), 2.0);
        float pulse = 0.75 + 0.25 * sin(uTime * (2.0 + 6.0 * uDial));
        glow += vec3(2.2, 0.40, 0.10) * (0.03 + uDome * pulse) * (0.15 + 0.85 * core * core);
    } else {
        triplanar(vRest, n, 0.0, 1.3, s);
        s.albedo *= (0.75 + 0.5 * patches) * (kind == 13 ? 0.45 : 1.0);
        if (kind == 13) s.rough = min(s.rough + 0.25, 1.0);
    }

    vec3 col = shade(s, view) + glow;
    // The lit lenses of the locks light the metal round them.
    if (kind != 7) {
        for (int k = 0; k < uLocks && k < 7; ++k) {
            float a = 1.5707963 - 6.2831853 * float(k) / 7.0;
            vec3 lamp = vec3(cos(a) * 5.02, uCentreY + sin(a) * 5.02, sign(vPos.z) * 0.62);
            vec3 to = lamp - vPos;
            float d2 = dot(to, to);
            float power = (0.35 + (k == uLocks - 1 ? 2.5 * uLockFlash : 0.0)) / (1.0 + d2 * 7.0);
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

    // Its own light: a deep blue body crossed by bright threads that drift and merge.
    float threads = caustics(vec3(disc * 0.50 + n.xy * 0.30, uTime * 0.22));
    float body = windingNoise(vec3(disc * 0.30, uTime * 0.10)) * 0.7 + 0.5;
    vec3 light = mix(vec3(0.015, 0.11, 0.40), vec3(0.05, 0.28, 0.72), clamp(body, 0.0, 1.0)) + vec3(0.50, 0.85, 1.0) * threads * 1.05;
    light += vec3(0.55, 0.88, 1.0) * smoothstep(0.93, 1.0, vS) * 0.9;                       // brighter where it meets the ring
    // The eruption is thicker, brighter, and foams where it churns.
    // The eruption is a body of that light, clear and blue where it is smooth, white with foam where it
    // churns; the foam takes the light of the sun and the sky, and the edges glow with what passes through.
    float foam = smoothstep(0.30, 0.85, windingNoise(vPos * 1.1 + vec3(0.0, 0.0, uTime * 2.4)) * 0.9 + windingNoise(vPos * 3.7 - vec3(0.0, uTime * 1.6, 0.0)) * 0.5 + 0.45);
    vec3 froth = vec3(0.86, 0.94, 1.0) * (uSunColor * (0.25 + 0.75 * max(dot(n, uSunL), 0.0)) + uSky * 0.45 + 0.35);
    vec3 swell = light * 1.5 + vec3(0.35, 0.70, 1.0) * pow(1.0 - facing, 2.0) * 1.6;
    light = mix(light, mix(swell, froth * 1.2, foam * 0.75), vColumn);
    float through = mix(0.15, 0.32, vColumn) * (1.0 - fresnel);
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
    oCol = vec4(vec3(0.65, 0.88, 1.0) * soft * soft * vFade * 1.6, 1.0);
})";

constexpr int kSheetRings = 160, kSheetSectors = 288, kSprayDrops = 5000;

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

void GateRenderer::draw(const SiteView& view) {
    setSiteCommon(solidProgram_, view, noise_);
    setInt(solidProgram_, "uLocks", view.locks);
    setFloat(solidProgram_, "uOpen", view.gateOpen * (1.0 - view.gateClosing));
    setFloat(solidProgram_, "uDial", view.dial);
    setFloat(solidProgram_, "uLockFlash", view.lockFlash);
    setFloat(solidProgram_, "uDome", view.dome);
    setFloat(solidProgram_, "uBandTurn", view.bandTurn - std::floor(view.bandTurn));
    setFloat(solidProgram_, "uCentreY", kGateCentreHeightM);
    setVec3(solidProgram_, "uCameraM", view.cameraM);
    glUniform1iv(glGetUniformLocation(solidProgram_, "uDialled"), kGateLength, view.dialled);
    glUniform1iv(glGetUniformLocation(solidProgram_, "uKeys"), kGateLength, view.keys);
    glUniform1fv(glGetUniformLocation(solidProgram_, "uLockMove"), kGateLength, view.lockMove);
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
    if (view.gateOpen <= 0.001) return;
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    const int width = viewport[2], height = viewport[3];
    const CameraAxes cam = cameraAxes(view);
    const double age = std::min(view.gateAge, 1000.0), jet = gateJetLengthM(age);
    // The eruption throws far more light than the pool at rest.
    const double glow = view.gateOpen * (1.0 - view.gateClosing) * (1.0 + 2.6 * std::exp(-std::pow((age - 0.65) / 0.45, 2.0)));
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
