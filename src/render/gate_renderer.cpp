#include "render/gate_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "image/image_decode.h"
#include "model/gltf.h"
#include "model/tangents.h"

namespace wx {

double gateJetLengthM(double /*age*/) { return 0.0; }

namespace {

// Vertex material/part kinds for the solid shader.
constexpr float kSteps = 8, kStone = 9, kAlloy = 10, kKey = 11, kDome = 12, kGlass = 13, kLamp = 14, kVein = 15, kNode = 16, kCodeSlot = 17,
                kHoloScreen = 18, kRelaySteps = 19, kCeramic = 20, kTitanium = 21, kCoil = 22;

struct GateVertex {
    float px, py, pz, nx, ny, nz, u, v, kind, aux;
};

struct Frame {
    dvec3 o, x, y, z;
};

struct ProfilePoint {
    double r, h;
    bool round = false;
    float kind = -1;
};

class Builder {
public:
    std::vector<GateVertex> verts;

    void push(const dvec3& p, const dvec3& n, double u, double v, float kind, float aux) {
        verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), float(u), float(v), kind, aux});
    }

    void tri(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& inside, float kind, float aux, const dvec3* uv = nullptr) {
        dvec3 n = cross(b - a, c - a);
        if (length(n) < 1e-12) return;
        n = normalize(n);
        if (dot(n, (a + b + c) / 3.0 - inside) < 0) n = -n;
        const dvec3 zero[3] = {};
        const dvec3* t = uv ? uv : zero;
        push(a, n, t[0].x, t[0].y, kind, aux);
        push(b, n, t[1].x, t[1].y, kind, aux);
        push(c, n, t[2].x, t[2].y, kind, aux);
    }

    void quad(const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& d, const dvec3& inside, float kind, float aux) {
        tri(a, b, c, inside, kind, aux);
        tri(a, c, d, inside, kind, aux);
    }

    void revolve(const Frame& f, const std::vector<ProfilePoint>& profile, int segments, float kind, float aux, double repeats, double tilesPerMetre,
                 bool closed = false) {
        const size_t count = profile.size(), edges = closed ? count : count - 1;
        std::vector<dvec3> edgeNormal(edges);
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
                push(at(a, a0), nrm(na, a0), u0, v0, k, aux);
                push(at(a, a1), nrm(na, a1), u1, v0, k, aux);
                push(at(b, a1), nrm(nb, a1), u1, v1, k, aux);
                push(at(a, a0), nrm(na, a0), u0, v0, k, aux);
                push(at(b, a1), nrm(nb, a1), u1, v1, k, aux);
                push(at(b, a0), nrm(nb, a0), u0, v1, k, aux);
            }
            along += len;
        }
    }

    void chamferBox(const Frame& f, const dvec3& half, double bevel, float kind, float aux, bool faceUv = false) {
        const double h[3] = {half.x, half.y, half.z};
        const dvec3 axis[3] = {f.x, f.y, f.z};
        auto vertex = [&](int a, const int s[3]) {
            dvec3 p = f.o;
            for (int i = 0; i < 3; ++i) p += axis[i] * (s[i] * (i == a ? h[i] : h[i] - bevel));
            return p;
        };
        auto emit = [&](const dvec3& a, const dvec3& b, const dvec3& c) {
            if (!faceUv) { tri(a, b, c, f.o, kind, aux); return; }
            dvec3 uv[3];
            const dvec3* p[3] = {&a, &b, &c};
            for (int i = 0; i < 3; ++i) uv[i] = {0.5 + 0.5 * dot(*p[i] - f.o, f.x) / half.x, 0.5 + 0.5 * dot(*p[i] - f.o, f.y) / half.y, 0};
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
};

// Extrudes a convex 2D polygon along f.z with a top bevel.
void extrude(Builder& b, const Frame& f, std::vector<dvec3> outline, double bottom, double top, double bevel, float kind, float aux, double apex = 0.0) {
    const size_t n = outline.size();
    double area = 0;
    for (size_t i = 0; i < n; ++i) area += outline[i].x * outline[(i + 1) % n].y - outline[(i + 1) % n].x * outline[i].y;
    if (area < 0) std::reverse(outline.begin(), outline.end());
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

// Extrudes a convex 2D polygon in the XY plane along Z in [-halfZ, +halfZ] with crisp 45-degree
// architectural bevels on both the front (+Z) and back (-Z) faces.
void extrudeBeveledXY(Builder& b, std::vector<dvec3> poly, double zCenter, double halfZ, double bevelZ, double bevelXY, float kind, float aux) {
    const size_t n = poly.size();
    double area = 0;
    for (size_t i = 0; i < n; ++i) area += poly[i].x * poly[(i + 1) % n].y - poly[(i + 1) % n].x * poly[i].y;
    if (area < 0) std::reverse(poly.begin(), poly.end());
    std::vector<dvec3> inset(n);
    dvec3 centre;
    for (size_t i = 0; i < n; ++i) {
        const dvec3 &prev = poly[(i + n - 1) % n], &here = poly[i], &next = poly[(i + 1) % n];
        const dvec3 d0 = normalize(here - prev), d1 = normalize(next - here);
        const dvec3 n0(-d0.y, d0.x, 0), n1(-d1.y, d1.x, 0);
        const double denom = std::max(0.35, 1.0 + dot(n0, n1));
        inset[i] = here + (n0 + n1) * (bevelXY / denom);
        centre += here / double(n);
    }
    const double z0 = zCenter - halfZ, z1 = zCenter + halfZ;
    const double zb0 = z0 + bevelZ, zb1 = z1 - bevelZ;
    const dvec3 inside(centre.x, centre.y, zCenter);
    auto pt = [](const dvec3& p, double z) { return dvec3(p.x, p.y, z); };
    for (size_t i = 0; i < n; ++i) {
        const size_t j = (i + 1) % n;
        b.quad(pt(poly[i], zb0), pt(poly[j], zb0), pt(poly[j], zb1), pt(poly[i], zb1), inside, kind, aux);
        b.quad(pt(poly[i], zb1), pt(poly[j], zb1), pt(inset[j], z1), pt(inset[i], z1), inside, kind, aux);
        b.quad(pt(inset[i], z0), pt(inset[j], z0), pt(poly[j], zb0), pt(poly[i], zb0), inside, kind, aux);
        b.tri(pt(centre, z1), pt(inset[i], z1), pt(inset[j], z1), inside, kind, aux);
        b.tri(pt(centre, z0), pt(inset[j], z0), pt(inset[i], z0), inside, kind, aux);
    }
}

// Emits a crisp razor-thin bar along segment a -> b in the XY plane (for golden inlay veins).
void addSegmentXY(Builder& b, const dvec3& a, const dvec3& c, double zCenter, double halfW, double halfZ, float kind, float aux) {
    const dvec3 diff = c - a;
    const double len = length(diff);
    if (len < 1e-6) return;
    const dvec3 dir = diff / len;
    const dvec3 perp(-dir.y, dir.x, 0.0);
    const dvec3 mid = (a + c) * 0.5 + dvec3(0, 0, zCenter);
    const Frame f{mid, dir, perp, dvec3(0, 0, 1)};
    b.chamferBox(f, {len * 0.5 + halfW * 0.85, halfW, halfZ}, std::min(halfW, halfZ) * 0.35, kind, aux);
}

// ---------------------------------------------------------------------------------------------
// Sleek angled dark-stone & cyan-glass holographic console (shared by Arch & Relay).
// When includeScreen is false, only the solid pedestal & metallic collar are emitted (the Arch
// draws its tilted cyan-glass screen in a dedicated translucent pass in drawSurface).

void buildConsole(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north, bool relayStyle, bool includeScreen = true) {
    const double z = -kConsoleDistanceM;

    // Slim dark basalt base plate.
    b.chamferBox({{0, 0.032, z}, east, up, north}, {0.46, 0.032, 0.30}, 0.014, relayStyle ? kTitanium : kStone, 0);

    // Slender angled pedestal leaning gently backward (~11 deg).
    const double pedTilt = 0.19;
    const dvec3 pedUp(0, std::cos(pedTilt), std::sin(pedTilt));
    const dvec3 pedFwd(0, -std::sin(pedTilt), std::cos(pedTilt));
    const dvec3 pedCenter(0, 0.48, z + 0.03);
    // Dark stone central monolith core.
    b.chamferBox({pedCenter, east, pedUp, pedFwd}, {0.26, 0.46, 0.13}, 0.025, relayStyle ? kTitanium : kStone, 0);
    // Flanking brushed titanium side rails.
    for (double s : {-1.0, 1.0}) {
        b.chamferBox({pedCenter + east * (s * 0.285), east, pedUp, pedFwd}, {0.042, 0.48, 0.155}, 0.012, kTitanium, 0);
    }

    // Tilted glowing cyan-glass holographic tablet screen rising from the pedestal.
    const double screenTilt = 0.44;  // ~25 deg from vertical, facing south toward the user
    const dvec3 scrUp(0, std::cos(screenTilt), std::sin(screenTilt));
    const dvec3 scrNormal(0, std::sin(screenTilt), -std::cos(screenTilt));
    const dvec3 scrCenter(0, 1.24, z + 0.02);
    const Frame scrFrame{scrCenter, east, scrUp, scrNormal};

    // Thin dark metallic collar holding the bottom of the tablet.
    b.chamferBox({scrCenter - scrUp * 0.41, east, scrUp, scrNormal}, {0.36, 0.055, 0.038}, 0.010, kTitanium, 0);
    if (!includeScreen) return;

    // Sleek glowing cyan holographic display pane (faceUv = true so shader draws crisp UI lines).
    b.chamferBox(scrFrame, {0.37, 0.44, 0.014}, 0.005, kHoloScreen, 0, true);
    // Thin glowing rim frame around the holographic tablet.
    for (double s : {-1.0, 1.0}) {
        b.chamferBox({scrCenter + east * (s * 0.372), east, scrUp, scrNormal}, {0.009, 0.44, 0.018}, 0.003, kCoil, 0);
        b.chamferBox({scrCenter + scrUp * (s * 0.442), east, scrUp, scrNormal}, {0.375, 0.009, 0.018}, 0.003, kCoil, 0);
    }

    // 7 illuminated code-display slots along the top header of the tablet (grouped 3 - 3 - 1).
    const double slotX[7] = {-0.26, -0.19, -0.12, -0.02, 0.05, 0.12, 0.22};
    for (int i = 0; i < kGateLength; ++i) {
        b.chamferBox({scrCenter + east * slotX[i] + scrUp * 0.33 + scrNormal * 0.016, east, scrUp, scrNormal}, {0.026, 0.030, 0.005}, 0.002, kCodeSlot,
                     float(i));
    }

    // 36 compact holographic touch-keys in a 9 x 4 grid on the lower half of the tablet.
    for (int symbol = 0; symbol < kGateSymbols; ++symbol) {
        const int col = symbol % 9, row = symbol / 9;
        const double kx = (col - 4.0) * 0.072;
        const double ky = -0.04 - row * 0.056;
        b.chamferBox({scrCenter + east * kx + scrUp * ky + scrNormal * 0.016, east, scrUp, scrNormal}, {0.026, 0.018, 0.004}, 0.002, kKey, float(symbol),
                     true);
    }

    // Sleek activation bar near the bottom of the tablet.
    b.chamferBox({scrCenter - scrUp * 0.31 + scrNormal * 0.017, east, scrUp, scrNormal}, {0.18, 0.018, 0.006}, 0.003, kDome, 0);
}

std::vector<GateVertex> buildHoloScreenMesh() {
    Builder b;
    const dvec3 east(1, 0, 0);
    const double z = -kConsoleDistanceM;
    const double screenTilt = 0.44;
    const dvec3 scrUp(0, std::cos(screenTilt), std::sin(screenTilt));
    const dvec3 scrNormal(0, std::sin(screenTilt), -std::cos(screenTilt));
    const dvec3 scrCenter(0, 1.24, z + 0.02);
    const Frame scrFrame{scrCenter, east, scrUp, scrNormal};

    // Thin semi-transparent cyan-glass display pane (drawn with GL_BLEND).
    b.chamferBox(scrFrame, {0.38, 0.45, 0.011}, 0.005, kHoloScreen, 0, true);
    // Crisp glowing glass rim frame.
    for (double s : {-1.0, 1.0}) {
        b.chamferBox({scrCenter + east * (s * 0.382), east, scrUp, scrNormal}, {0.007, 0.45, 0.014}, 0.002, kCoil, 0);
        b.chamferBox({scrCenter + scrUp * (s * 0.452), east, scrUp, scrNormal}, {0.385, 0.007, 0.014}, 0.002, kCoil, 0);
    }
    // 7 illuminated code-display slots along the top header.
    const double slotX[7] = {-0.26, -0.19, -0.12, -0.02, 0.05, 0.12, 0.22};
    for (int i = 0; i < kGateLength; ++i) {
        b.chamferBox({scrCenter + east * slotX[i] + scrUp * 0.335 + scrNormal * 0.013, east, scrUp, scrNormal}, {0.024, 0.026, 0.003}, 0.001,
                     kCodeSlot, float(i));
    }
    // 36 holographic touch-keys on the lower half.
    for (int symbol = 0; symbol < kGateSymbols; ++symbol) {
        const int col = symbol % 9, row = symbol / 9;
        const double kx = (col - 4.0) * 0.072;
        const double ky = -0.05 - row * 0.054;
        b.chamferBox({scrCenter + east * kx + scrUp * ky + scrNormal * 0.013, east, scrUp, scrNormal}, {0.024, 0.015, 0.003}, 0.001, kKey,
                     float(symbol), true);
    }
    // Sleek activation bar near the bottom.
    b.chamferBox({scrCenter - scrUp * 0.32 + scrNormal * 0.014, east, scrUp, scrNormal}, {0.18, 0.015, 0.004}, 0.002, kDome, 0);
    return b.verts;
}

// ---------------------------------------------------------------------------------------------
// Option 2: Prismatic Arch (asymmetric hexagonal basalt monolith + crisp golden inlay veins +
// dark hexagonal stepped platform).

void buildHexPlatform(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north) {
    const Frame ground{{0, 0, 0}, east, north, up};
    // 5 crisp dark basalt hexagonal steps (flat front/back edges facing south & north).
    const double radii[5] = {9.4, 8.6, 7.8, 7.0, 6.2};
    for (int s = 0; s < 5; ++s) {
        const double r = radii[s];
        const double bottom = (s == 0) ? -1.0 : s * 0.24;
        const double top = (s + 1) * 0.24;
        std::vector<dvec3> hex;
        hex.reserve(6);
        for (int k = 0; k < 6; ++k) {
            const double a = kPi * k / 3.0;  // 0, 60, 120, 180, 240, 300 deg -> flat south/north edges
            hex.push_back({std::cos(a) * r, std::sin(a) * r, 0.0});
        }
        extrude(b, ground, hex, bottom, top, 0.028, kSteps, 0);
    }
    // Subtle recessed warm amber step marker lamps on the top hexagonal riser.
    for (int k = 0; k < 6; ++k) {
        const double a0 = kPi * k / 3.0, a1 = kPi * ((k + 1) % 6) / 3.0;
        const dvec3 p0(std::cos(a0) * 6.22, 0, std::sin(a0) * 6.22);
        const dvec3 p1(std::cos(a1) * 6.22, 0, std::sin(a1) * 6.22);
        const dvec3 edge = normalize(p1 - p0);
        const dvec3 out = normalize(cross(up, edge));
        for (double t : {0.25, 0.50, 0.75}) {
            const dvec3 p = p0 + (p1 - p0) * t + up * 1.08;
            b.chamferBox({p, edge, up, out}, {0.16, 0.016, 0.018}, 0.005, kLamp, 0);
        }
    }
}

void buildPrismaticArch(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north) {
    // Threshold sill flush with the hexagonal opening base.
    b.chamferBox({{0, 1.22, 0}, east, up, north}, {2.30, 0.035, 0.92}, 0.015, kStone, 0);
    b.chamferBox({{0, 1.258, 0}, east, up, north}, {2.18, 0.012, 0.08}, 0.004, kVein, 0.05f);

    // Inner hexagonal opening vertices (CCW from bottom-left):
    // Narrower at bottom & top, widest at mid-height (y = 3.65), gently asymmetric pitched top.
    const dvec3 I0(-2.15, 1.22, 0.0);
    const dvec3 I1(-3.25, 3.65, 0.0);
    const dvec3 I2(-1.65, 8.75, 0.0);
    const dvec3 I2b(0.00, 8.52, 0.0);
    const dvec3 I3(1.65, 8.30, 0.0);
    const dvec3 I4(3.25, 3.65, 0.0);
    const dvec3 I5(2.15, 1.22, 0.0);

    // Outer asymmetric monolithic hexagonal silhouette vertices:
    // Left crown rises sharply higher and steps down at the center seam onto the right crown.
    const dvec3 O0(-3.75, 1.20, 0.0);
    const dvec3 O1(-5.35, 3.70, 0.0);
    const dvec3 O2(-3.00, 11.15, 0.0);
    const dvec3 O2bL(-0.08, 10.35, 0.0);
    const dvec3 O2bR(-0.08, 10.02, 0.0);
    const dvec3 O3(3.05, 9.40, 0.0);
    const dvec3 O4(5.25, 3.55, 0.0);
    const dvec3 O5(3.75, 1.20, 0.0);

    const double halfZ = 1.08;
    const double bevelZ = 0.20;
    const double bevelXY = 0.14;

    // 6 sculpted, beveled monolithic basalt slabs forming the asymmetric hexagonal arch.
    extrudeBeveledXY(b, {I0, O0, O1, I1}, 0.0, halfZ, bevelZ, bevelXY, kStone, 0);
    extrudeBeveledXY(b, {I1, O1, O2, I2}, 0.0, halfZ, bevelZ, bevelXY, kStone, 0);
    extrudeBeveledXY(b, {I2, O2, O2bL, I2b}, 0.0, halfZ + 0.06, bevelZ, bevelXY, kStone, 0);
    extrudeBeveledXY(b, {I2b, O2bR, O3, I3}, 0.0, halfZ - 0.04, bevelZ, bevelXY, kStone, 0);
    extrudeBeveledXY(b, {I3, O3, O4, I4}, 0.0, halfZ, bevelZ, bevelXY, kStone, 0);
    extrudeBeveledXY(b, {I4, O4, O5, I5}, 0.0, halfZ, bevelZ, bevelXY, kStone, 0);

    // Recessed secondary outer flank armor plates (left & right side architectural facets).
    const dvec3 L_lo = O1 + (O2 - O1) * 0.14;
    const dvec3 L_hi = O1 + (O2 - O1) * 0.62;
    const dvec3 L_out = normalize(dvec3(-(O2.y - O1.y), O2.x - O1.x, 0.0));  // outward-left
    extrudeBeveledXY(b, {L_lo, L_lo + L_out * 0.34, L_hi + L_out * 0.24, L_hi}, 0.0, 0.72, 0.14, 0.08, kStone, 0);

    const dvec3 R_lo = O4 + (O3 - O4) * 0.12;
    const dvec3 R_hi = O4 + (O3 - O4) * 0.56;
    const dvec3 R_out = normalize(dvec3(O3.y - O4.y, -(O3.x - O4.x), 0.0));  // outward-right
    extrudeBeveledXY(b, {R_lo, R_hi, R_hi + R_out * 0.24, R_lo + R_out * 0.32}, 0.0, 0.72, 0.14, 0.08, kStone, 0);

    // Razor-thin continuous golden recessed inlay lines tracing the inner & mid-frame hexagon.
    const dvec3 innerRing[6] = {I0, I1, I2, I3, I4, I5};
    const dvec3 midRing[6] = {
        I0 + (O0 - I0) * 0.42,
        I1 + (O1 - I1) * 0.42,
        I2 + (O2 - I2) * 0.40,
        I3 + (O3 - I3) * 0.40,
        I4 + (O4 - I4) * 0.42,
        I5 + (O5 - I5) * 0.42,
    };

    const dvec3 midCrown = midRing[2] + (midRing[3] - midRing[2]) * 0.48;
    for (double face : {-1.0, 1.0}) {
        const double zFace = face * (halfZ + 0.008);
        const double zCrownL = face * (halfZ + 0.068);
        const double zInner = face * (halfZ - 0.18);
        // Continuous mid-frame hexagonal golden vein (stepping cleanly over the thicker left crown slab).
        addSegmentXY(b, midRing[0], midRing[1], zFace, 0.032, 0.024, kVein, 0);
        addSegmentXY(b, midRing[1], midRing[2], zFace, 0.032, 0.024, kVein, 0);
        addSegmentXY(b, midRing[2], midCrown, zCrownL, 0.032, 0.024, kVein, 0);
        addSegmentXY(b, midCrown, midRing[3], zFace, 0.032, 0.024, kVein, 0);
        addSegmentXY(b, midRing[3], midRing[4], zFace, 0.032, 0.024, kVein, 0);
        addSegmentXY(b, midRing[4], midRing[5], zFace, 0.032, 0.024, kVein, 0);
        // Iconic upper-left diagonal crown golden seam rising to the asymmetric peak.
        addSegmentXY(b, midRing[2], O2 + (I2 - O2) * 0.12, zCrownL, 0.028, 0.022, kVein, 0);

        // Continuous inner-rim golden glowing frame hugging the hexagonal opening.
        for (int i = 0; i < 5; ++i) {
            addSegmentXY(b, innerRing[i], innerRing[i + 1], zInner, 0.034, 0.028, kVein, 0);
        }
        // Bottom inner threshold golden line.
        addSegmentXY(b, I0, I5, zInner, 0.028, 0.024, kVein, 0);
    }

    // Inner jamb luminous golden core strips facing directly into the opening.
    for (int i = 0; i < 5; ++i) {
        addSegmentXY(b, innerRing[i], innerRing[i + 1], 0.0, 0.028, 0.08, kVein, 0);
    }

    // 7 sleek flush golden harmonic lock bars along the mid-frame hexagonal vein (3 left, 3 right, 1 crown).
    const dvec3 lockPts[7] = {
        midRing[0] + (midRing[1] - midRing[0]) * 0.55,
        midRing[1] + (midRing[2] - midRing[1]) * 0.30,
        midRing[1] + (midRing[2] - midRing[1]) * 0.72,
        midRing[4] + (midRing[5] - midRing[4]) * 0.45,
        midRing[3] + (midRing[4] - midRing[3]) * 0.70,
        midRing[3] + (midRing[4] - midRing[3]) * 0.28,
        midRing[2] + (midRing[3] - midRing[2]) * 0.50,
    };
    const dvec3 lockDirs[7] = {
        normalize(midRing[1] - midRing[0]),
        normalize(midRing[2] - midRing[1]),
        normalize(midRing[2] - midRing[1]),
        normalize(midRing[5] - midRing[4]),
        normalize(midRing[4] - midRing[3]),
        normalize(midRing[4] - midRing[3]),
        normalize(midRing[3] - midRing[2]),
    };
    for (int i = 0; i < 7; ++i) {
        const dvec3 dir = lockDirs[i];
        const dvec3 perp(-dir.y, dir.x, 0.0);
        for (double face : {-1.0, 1.0}) {
            const double zf = face * (halfZ + (i == 6 ? 0.055 : 0.022));
            b.chamferBox({lockPts[i] + dvec3(0, 0, zf), dir, perp, north}, {0.22, 0.068, 0.028}, 0.012, kNode, float(i));
        }
    }
}

std::vector<GateVertex> buildArchGate() {
    Builder b;
    const dvec3 east(1, 0, 0), up(0, 1, 0), north(0, 0, 1);
    buildHexPlatform(b, east, up, north);
    buildPrismaticArch(b, east, up, north);
    buildConsole(b, east, up, north, false, false);
    return b.verts;
}

// ---------------------------------------------------------------------------------------------
// Option 1: Wormhole Relay (3 sleek oblique ceramic/titanium pylons at 120 deg with glowing
// cyan electromagnetic coils + circular light architectural stepped platform).

void buildCircularPlatform(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north) {
    const Frame ground{{0, 0, 0}, east, north, up};
    // 5 crisp circular light-stone architectural steps rising to y = 1.20m.
    b.revolve(ground,
              {{8.8, -1.0}, {8.8, 0.22}, {8.78, 0.24, true}, {8.1, 0.24}, {8.1, 0.46}, {8.08, 0.48, true}, {7.4, 0.48}, {7.4, 0.70},
               {7.38, 0.72, true}, {6.7, 0.72}, {6.7, 0.94}, {6.68, 0.96, true}, {6.0, 0.96}, {6.0, 1.18}, {5.98, 1.20, true}, {0.0, 1.20}},
              128, kRelaySteps, 0, 1, 1);
    // Flush metallic deck ring inlaid on the top platform.
    b.revolve(ground, {{5.65, 1.20}, {5.65, 1.215}, {5.45, 1.215}, {5.45, 1.20}}, 128, kTitanium, 0, 16, 1);
    b.revolve(ground, {{3.35, 1.20}, {3.35, 1.215}, {3.20, 1.215}, {3.20, 1.20}}, 128, kTitanium, 0, 16, 1);
    // Warm-white recessed perimeter floor lights around the outer plaza ring.
    for (int i = 0; i < 24; ++i) {
        const double a = 2.0 * kPi * (i + 0.5) / 24.0;
        const dvec3 radial(std::sin(a), 0, std::cos(a)), tangent(std::cos(a), 0, -std::sin(a));
        b.chamferBox({radial * 8.95 + up * 0.018, tangent, up, radial}, {0.14, 0.015, 0.07}, 0.005, kLamp, 0);
    }
}

void buildWormholeRelay(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north) {
    (void)east;
    (void)north;
    // 3 oblique pylons spaced at 120 deg: back (0 deg), front-right (+120 deg), front-left (+240 deg).
    for (int k = 0; k < 3; ++k) {
        const double a = 2.0 * kPi * k / 3.0;
        const dvec3 outDir(std::sin(a), 0.0, std::cos(a));
        const dvec3 right(std::cos(a), 0.0, -std::sin(a));

        // 1. Heavy dark titanium anchor buttress foot straddling the outer steps (r = 5.5 .. 8.2m).
        const dvec3 footBase = outDir * 6.65 + up * 0.95;
        b.chamferBox({footBase, right, up, outDir}, {0.82, 0.95, 1.25}, 0.08, kTitanium, 0);
        // Sloped outer stabilizer shoe reaching down to the ground at r = 8.4m.
        const dvec3 shoeDir = normalize(outDir * 0.78 - up * 0.62);
        const dvec3 shoePerp = normalize(cross(right, shoeDir));
        b.chamferBox({outDir * 7.85 + up * 0.72, right, shoePerp, shoeDir}, {0.58, 0.34, 1.15}, 0.06, kTitanium, 0);
        // Inner light-ceramic ankle guard plates flanking the foot.
        for (double s : {-1.0, 1.0}) {
            b.chamferBox({outDir * 5.85 + up * 1.45 + right * (s * 0.52), right, up, outDir}, {0.22, 0.42, 0.56}, 0.04, kCeramic, 0);
        }

        // 2. Circular mechanical hinge hub at r = 5.65, y = 2.25.
        const Frame hubFrame{outDir * 5.65 + up * 2.25, outDir, up, right};
        b.revolve(hubFrame,
                  {{0.0, -0.82}, {0.62, -0.82}, {0.68, -0.74}, {0.68, 0.74}, {0.62, 0.82}, {0.0, 0.82}},
                  24, kCeramic, 0, 1, 1);
        b.revolve(hubFrame,
                  {{0.0, -0.90}, {0.36, -0.90}, {0.40, -0.84}, {0.40, 0.84}, {0.36, 0.90}, {0.0, 0.90}},
                  24, kTitanium, 0, 1, 1);

        // 3. Main oblique leaning arm from (r = 5.55, y = 2.15) leaning inward to (r = 2.55, y = 9.95).
        const dvec3 pBase = outDir * 5.55 + up * 2.15;
        const dvec3 pTip = outDir * 2.55 + up * 9.95;
        const dvec3 armAxis = normalize(pTip - pBase);
        const double armLen = length(pTip - pBase);
        const dvec3 armOut = normalize(cross(right, armAxis));  // points outward-up perpendicular to arm

        // Dual hydraulic piston struts connecting outer foot to lower arm.
        for (double s : {-1.0, 1.0}) {
            const dvec3 h0 = outDir * 7.55 + up * 1.10 + right * (s * 0.46);
            const dvec3 h1 = pBase + armAxis * 2.2 + armOut * 0.55 + right * (s * 0.46);
            const dvec3 hDir = normalize(h1 - h0);
            const dvec3 hPerp = normalize(cross(right, hDir));
            b.chamferBox({(h0 + h1) * 0.5, right, hPerp, hDir}, {0.085, 0.085, length(h1 - h0) * 0.5}, 0.025, kAlloy, 0);
        }

        // Core dark titanium structural spine running the full length of the oblique arm.
        b.chamferBox({pBase + armAxis * (armLen * 0.50), right, armAxis, armOut}, {0.46, armLen * 0.50, 0.56}, 0.07, kTitanium, 0);

        // Sleek light-ceramic aerospace armor cladding along the lower-mid outer shell (t = 0.06 .. 0.68).
        const dvec3 cladMid = pBase + armAxis * (armLen * 0.37) + armOut * 0.28;
        b.chamferBox({cladMid, right, armAxis, armOut}, {0.62, armLen * 0.31, 0.46}, 0.08, kCeramic, 0);
        // Mid-section stepped ceramic side cowlings.
        for (double s : {-1.0, 1.0}) {
            b.chamferBox({pBase + armAxis * (armLen * 0.42) + right * (s * 0.56) + armOut * 0.06, right, armAxis, armOut}, {0.14, armLen * 0.24, 0.52},
                         0.04, kCeramic, 0);
        }

        // Upper tapered dark-titanium crown housing (t = 0.66 .. 1.00).
        const dvec3 tipMid = pBase + armAxis * (armLen * 0.83) + armOut * 0.08;
        b.chamferBox({tipMid, right, armAxis, armOut}, {0.42, armLen * 0.17, 0.48}, 0.07, kTitanium, 0);
        // Subtle glowing cyan emitter slit near the inner tip.
        b.chamferBox({pBase + armAxis * (armLen * 0.86) - armOut * 0.42, right, armAxis, armOut}, {0.08, 0.52, 0.05}, 0.015, kCoil, float(k));

        // 11 stacked glowing electric-cyan electromagnetic coil fins recessed along the inner face
        // (facing directly toward the central focal point (0, 5.25, 0)).
        for (int c = 0; c < 11; ++c) {
            const double t = 0.24 + (double(c) / 10.0) * 0.42;
            const dvec3 coilPos = pBase + armAxis * (armLen * t) - armOut * 0.62;
            b.chamferBox({coilPos, right, armAxis, armOut}, {0.36, 0.072, 0.16}, 0.018, kCoil, float(c));
        }
        // Dark titanium protective rail ribs flanking the electromagnetic coils.
        for (double s : {-1.0, 1.0}) {
            b.chamferBox({pBase + armAxis * (armLen * 0.45) - armOut * 0.48 + right * (s * 0.36), right, armAxis, armOut}, {0.065, armLen * 0.24, 0.18},
                         0.02, kTitanium, 0);
        }
    }
}

std::vector<GateVertex> buildRelayGate() {
    Builder b;
    const dvec3 east(1, 0, 0), up(0, 1, 0), north(0, 0, 1);
    buildCircularPlatform(b, east, up, north);
    buildWormholeRelay(b, east, up, north);
    buildConsole(b, east, up, north, true);
    return b.verts;
}

// ---------------------------------------------------------------------------------------------
// Solid shader: clean matte carved dark basalt stone + crisp golden veins (Prismatic Arch),
// aerospace ceramic + dark titanium + cyan electromagnetic coils (Wormhole Relay), and sleek
// glowing cyan-glass holographic console.

const char* kSolidVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec2 aUv; layout(location=3) in vec2 aKind;
uniform int uKeys[7];
uniform vec3 uSunDir;
out vec3 vRel; out vec3 vPos; out vec3 vRest; out vec3 vNormal; out vec3 vSun; out vec2 vUv;
flat out float vKind; flat out float vAux;
void main() {
    vec3 p = aPos;
    int kind = int(aKind.x + 0.5);
    if (kind == 11) {
        int symbol = int(aKind.y + 0.5);
        for (int i = 0; i < 7; ++i)
            if (uKeys[i] == symbol) p -= vec3(0.0, 0.4258, -0.9048) * 0.004;
    }
    vRel = placed(p);
    vPos = p;
    vRest = aPos;
    vNormal = aNormal;
    vSun = transpose(uAxes) * uSunDir;
    vUv = aUv;
    vKind = aKind.x;
    vAux = aKind.y;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kSolidFs = R"(
in vec3 vRel; in vec3 vPos; in vec3 vRest; in vec3 vNormal; in vec3 vSun; in vec2 vUv;
flat in float vKind; flat in float vAux;
uniform sampler2DArray uAlbedo, uNormalMap, uSigns;
uniform vec3 uCameraM;
uniform int uLocks;
uniform int uDialled[7];
uniform int uKeys[7];
uniform float uOpen, uAge, uDial, uLockFlash, uDome, uPower;
out vec4 oCol;
const float kPi = 3.14159265;

struct Surface {
    vec3 albedo;
    float metal, rough, ao;
    vec3 n;
};

vec3 surroundings(vec3 dir, float rough) {
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    vec3 zenith = mix(vec3(grey), uSky, 0.5);
    vec3 horizon = mix(vec3(grey), uSky, 0.25) * 1.35 + 0.015;
    vec3 air = mix(horizon, zenith, smoothstep(0.0, 0.7, dir.y));
    vec3 ground = vec3(0.34, 0.32, 0.30) * (uSunColor * max(vSun.y, 0.0) * 0.8 + zenith * 0.45 + 0.01);
    return mix(ground, air, smoothstep(-0.08 - rough * 0.5, 0.08 + rough * 0.5, dir.y));
}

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
    s.n = normalize(n + bump * 0.75);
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
    vec3 col = (diffuse + min(d * g / (4.0 * nl * nv + 1e-4), 60.0) * f * kPi) * nl * uSunColor * cityShadow(vPos);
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
    if (dot(n, view) < 0.0 && (kind == 8 || kind == 9 || kind == 19)) n = -n;
    float patches = rich(vRest * 0.18) * 0.6 + rich(vRest * 0.55 + 0.3) * 0.4;
    float pixel = length(fwidth(vRest)) + 1e-4;

    float hNorm = clamp((vRest.y - 1.20) / 9.2, 0.0, 1.0);
    float dialReach = float(uLocks) / 7.0;
    float openSurge = uOpen > 0.001 ? clamp(uAge / 0.65, 0.0, 1.0) : 0.0;
    float veinReach = max(dialReach, openSurge);
    float veinActive = 1.0 - smoothstep(veinReach - 0.08, veinReach + 0.02, hNorm);

    Surface s;
    vec3 glow = vec3(0.0);
    if (kind == 8) {
        // Dark carved basalt hexagonal stepped platform.
        triplanar(vRest, n, 1.0, 2.4, s);
        s.albedo = vec3(0.085, 0.088, 0.096) * (0.80 + 0.35 * patches);
        s.metal = 0.04;
        s.rough = clamp(0.68 + 0.18 * patches, 0.55, 0.90);
        // Subtle architectural slab joints on the horizontal treads.
        float gridX = abs(fract(vRest.x * 0.55) - 0.5);
        float gridZ = abs(fract(vRest.z * 0.55) - 0.5);
        float seam = (1.0 - smoothstep(0.008, 0.008 + pixel, min(gridX, gridZ) / 0.55)) * step(0.6, n.y);
        s.albedo *= 1.0 - 0.45 * seam;
        s.ao *= 1.0 - 0.35 * seam;
    } else if (kind == 19) {
        // Clean light architectural concrete/stone circular stepped platform (Wormhole Relay).
        triplanar(vRest, n, 1.0, 2.6, s);
        s.albedo = vec3(0.46, 0.47, 0.48) * (0.88 + 0.20 * patches);
        s.metal = 0.02;
        s.rough = clamp(0.62 + 0.18 * patches, 0.48, 0.85);
        float away = length(vRest.xz);
        float count = away < 3.4 ? 12.0 : 24.0;
        float slice = atan(vRest.z, vRest.x) / 6.2831853 * count;
        float across = min(fract(slice), 1.0 - fract(slice)) * 6.2831853 * max(away, 0.5) / count;
        float joint = (1.0 - smoothstep(0.009, 0.009 + pixel, across)) * step(0.6, n.y);
        s.albedo *= 1.0 - 0.32 * joint;
        s.ao *= 1.0 - 0.25 * joint;
    } else if (kind == 9) {
        // Clean matte carved dark basalt/slate monolith stone (NO speckled yellow noise).
        triplanar(vRest, n, 1.0, 2.8, s);
        s.albedo = vec3(0.072, 0.074, 0.080) * (0.82 + 0.34 * patches);
        s.metal = 0.06;
        s.rough = clamp(0.66 + 0.22 * patches, 0.52, 0.90);
        // Subtle architectural panel seam darkening along horizontal block courses.
        float seamY = abs(fract(vRest.y * 0.38) - 0.5) / 0.38;
        float seam = 1.0 - smoothstep(0.008, 0.008 + pixel * 1.4, seamY);
        s.albedo *= 1.0 - 0.32 * seam;
        s.ao *= 1.0 - 0.28 * seam;
    } else if (kind == 20) {
        // Aerospace matte off-white / light-grey ceramic composite armor (Wormhole Relay).
        triplanar(vRest, n, 0.0, 1.8, s);
        s.albedo = vec3(0.56, 0.57, 0.58) * (0.92 + 0.14 * patches);
        s.metal = 0.10;
        s.rough = clamp(0.36 + 0.14 * patches, 0.28, 0.55);
        s.n = normalize(mix(n, s.n, 0.35));
    } else if (kind == 21) {
        // Dark brushed gunmetal/titanium structural frame (Wormhole Relay & console rails).
        triplanar(vRest, n, 0.0, 1.1, s);
        s.albedo = vec3(0.11, 0.12, 0.135) * (0.85 + 0.25 * patches);
        s.metal = 0.82;
        s.rough = clamp(0.34 + 0.16 * patches, 0.24, 0.52);
        s.n = normalize(mix(n, s.n, 0.45));
    } else if (kind == 10) {
        // Brushed warm metallic alloy / hydraulic pistons.
        triplanar(vRest, n, 0.0, 0.8, s);
        s.albedo = vec3(0.54, 0.48, 0.38) * (0.85 + 0.25 * patches);
        s.metal = 0.92;
        s.rough = clamp(0.24 + 0.14 * patches, 0.16, 0.42);
    } else if (kind == 15) {
        // Razor-thin continuous golden recessed inlay veins.
        s.albedo = vec3(0.82, 0.62, 0.24);
        s.metal = 0.90;
        s.rough = 0.20;
        s.ao = 1.0;
        s.n = n;
        float pulse = 0.90 + 0.10 * sin(uTime * 3.5 - hNorm * 8.0);
        float intensity = 0.55 + veinActive * (0.55 * uDial + 2.15 * uOpen + 1.2 * uLockFlash);
        glow += vec3(2.8, 1.85, 0.55) * intensity * pulse;
    } else if (kind == 16) {
        // Architectural golden lock bars along the hexagonal inlay.
        int nodeId = int(vAux + 0.5);
        bool on = nodeId < uLocks || uOpen > 0.05;
        float flash = (nodeId == uLocks - 1 || (nodeId == 6 && uLocks > 0)) ? uLockFlash : 0.0;
        s.albedo = vec3(0.45, 0.32, 0.12);
        s.metal = 0.85; s.rough = 0.18; s.ao = 1.0; s.n = n;
        glow += (on ? vec3(3.2, 2.05, 0.60) * (0.85 + 0.15 * sin(uTime * 4.0 + float(nodeId)))
                    : vec3(0.22, 0.14, 0.04)) + vec3(4.2, 2.9, 1.2) * flash;
    } else if (kind == 22) {
        // Glowing electric cyan-blue electromagnetic coils (Wormhole Relay).
        s.albedo = vec3(0.08, 0.24, 0.36);
        s.metal = 0.3; s.rough = 0.15; s.ao = 1.0; s.n = n;
        float pulse = 0.85 + 0.15 * sin(uTime * 5.0 - vAux * 0.6);
        float coilGlow = 0.45 + 0.65 * uDial + 1.95 * uOpen + 1.1 * uLockFlash;
        glow += vec3(0.35, 1.75, 3.20) * coilGlow * pulse;
    } else if (kind == 18) {
        // Sleek glowing cyan-glass holographic tablet display on the console.
        s.albedo = vec3(0.04, 0.12, 0.16);
        s.metal = 0.15; s.rough = 0.10; s.ao = 1.0; s.n = n;
        // Crisp procedural holographic UI header & data rows.
        float header = smoothstep(0.82, 0.84, vUv.y) * (1.0 - smoothstep(0.95, 0.97, vUv.y));
        float rowLine = smoothstep(0.75, 0.95, sin(vUv.y * 58.0)) * step(vUv.y, 0.78) * step(0.18, vUv.y);
        float barMask = step(0.10, vUv.x) * step(vUv.x, 0.90);
        float border = max(smoothstep(0.45, 0.50, abs(vUv.x - 0.5)), smoothstep(0.45, 0.50, abs(vUv.y - 0.5)));
        float ui = header * barMask * 0.55 + rowLine * barMask * 0.30 + border * 0.75 + 0.22;
        glow += vec3(0.28, 1.15, 1.55) * ui * (0.85 + 0.35 * uOpen);
    } else if (kind == 14) {
        // Warm perimeter step riser lamps.
        s.albedo = vec3(0.08); s.metal = 0.0; s.rough = 0.2; s.ao = 1.0; s.n = n;
        glow += vec3(1.8, 1.45, 0.95) * (0.35 + 0.55 * uNight + 0.85 * uOpen);
    } else if (kind == 13) {
        s.albedo = vec3(0.04, 0.05, 0.06); s.metal = 0.2; s.rough = 0.12; s.ao = 1.0; s.n = n;
    } else if (kind == 17) {
        // 7 illuminated code slots on the holographic tablet header.
        int slot = int(vAux + 0.5);
        bool filled = uKeys[slot] >= 0 || slot < uLocks;
        s.albedo = vec3(0.05, 0.12, 0.16); s.metal = 0.1; s.rough = 0.12; s.ao = 1.0; s.n = n;
        glow += filled ? vec3(1.9, 2.5, 2.8) * 1.15 : vec3(0.22, 0.68, 0.85) * 0.55;
    } else if (kind == 11) {
        // Holographic touch-keys.
        s.albedo = vec3(0.06, 0.14, 0.18); s.metal = 0.2; s.rough = 0.2; s.ao = 1.0; s.n = n;
        int symbol = int(vAux + 0.5);
        bool pressed = false;
        for (int i = 0; i < 7; ++i) pressed = pressed || uKeys[i] == symbol;
        glow += pressed ? vec3(2.4, 2.0, 0.9) * 1.1 : vec3(0.24, 0.72, 0.92) * 0.42;
    } else if (kind == 12) {
        // Activation bar on the console.
        s.albedo = vec3(0.08, 0.18, 0.22); s.metal = 0.0; s.rough = 0.08; s.ao = 1.0; s.n = n;
        float pulse = 0.80 + 0.20 * sin(uTime * (2.0 + 4.0 * uDial));
        glow += vec3(0.55, 1.85, 2.40) * (0.40 + uDome * pulse);
    } else {
        triplanar(vRest, n, 0.0, 1.0, s);
    }

    if (kind != 8 && kind != 19) s.albedo *= mix(0.70, 1.0, uPower);
    vec3 col = shade(s, view) + glow * uPower;
    // Warm golden-amber local area illumination from the open prismatic arch onto the stone & steps.
    if ((kind == 8 || kind == 9) && (uOpen > 0.001 || uDial > 0.001)) {
        vec3 portalPt = vec3(clamp(vPos.x, -2.55, 2.55), clamp(vPos.y, 1.30, 8.45), 0.0);
        vec3 toP = portalPt - vPos;
        float dist = length(toP);
        vec3 lp = toP / max(dist, 0.05);
        float wrapNl = clamp((dot(s.n, lp) + 0.35) / 1.35, 0.0, 1.0);
        float atten = 1.0 / (dist * dist * 0.32 + 0.55) * smoothstep(10.5, 1.5, dist);
        float portalPow = (0.15 * uDial + 1.65 * uOpen) * uPower;
        col += s.albedo * vec3(1.85, 1.12, 0.34) * wrapNl * atten * portalPow;
    }
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// ---------------------------------------------------------------------------------------------
// HD GLB Prismatic Arch PBR shader: 2K volcanic basalt textures, tangent-space normal mapping,
// bevel edge-wear + crevice AO from COLOR_0, animated golden veins, and warm golden-amber
// local portal illumination cast onto the inner beveled walls and stepped platform.

const char* kArchGlbVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aTangent;
layout(location=3) in vec2 aUv;
layout(location=4) in vec4 aCol;
uniform vec3 uSunDir;
out vec3 vRel; out vec3 vPos; out vec3 vNormal; out vec4 vTangent; out vec3 vSun; out vec2 vUv; out vec4 vCol;
void main() {
    vRel = placed(aPos);
    vPos = aPos;
    vNormal = aNormal;
    vTangent = aTangent;
    vSun = transpose(uAxes) * uSunDir;
    vUv = aUv;
    vCol = aCol;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kArchGlbFs = R"(
in vec3 vRel; in vec3 vPos; in vec3 vNormal; in vec4 vTangent; in vec3 vSun; in vec2 vUv; in vec4 vCol;
uniform sampler2D uBaseTex, uMrTex, uNormalTex;
uniform vec4 uBaseColor;
uniform vec3 uEmissive, uCameraM;
uniform float uMetallic, uRoughness, uNormalScale, uEmissiveStrength;
uniform int uRole, uLocks;
uniform float uOpen, uAge, uDial, uLockFlash, uPower;
out vec4 oCol;
const float kPi = 3.14159265;

vec3 surroundings(vec3 dir, float rough) {
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    vec3 zenith = mix(vec3(grey), uSky, 0.5);
    vec3 horizon = mix(vec3(grey), uSky, 0.25) * 1.35 + 0.015;
    vec3 air = mix(horizon, zenith, smoothstep(0.0, 0.7, dir.y));
    vec3 ground = vec3(0.36, 0.34, 0.31) * (uSunColor * max(vSun.y, 0.0) * 0.8 + zenith * 0.45 + 0.01);
    return mix(ground, air, smoothstep(-0.08 - rough * 0.5, 0.08 + rough * 0.5, dir.y));
}

vec3 ggxLight(vec3 albedo, float metal, float rough, vec3 n, vec3 view, vec3 lightDir, vec3 radiance, float wrap) {
    float nlRaw = dot(n, lightDir);
    float nl = wrap > 0.0 ? clamp((nlRaw + wrap) / (1.0 + wrap), 0.0, 1.0) : max(nlRaw, 0.0);
    if (nl <= 0.0) return vec3(0.0);
    float nv = max(dot(n, view), 1e-3);
    vec3 h = normalize(lightDir + view);
    float nh = max(dot(n, h), 0.0), vh = max(dot(view, h), 0.0);
    float a = rough * rough, a2 = a * a;
    float d = a2 / (kPi * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0));
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float g = (nl / (nl * (1.0 - k) + k)) * (nv / (nv * (1.0 - k) + k));
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 f = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 diffuse = albedo * (1.0 - metal);
    float specNl = max(nlRaw, 0.0);
    vec3 spec = specNl > 0.0 ? min(d * g / (4.0 * specNl * nv + 1e-4), 50.0) * f * kPi * specNl : vec3(0.0);
    return (diffuse * nl + spec) * radiance;
}

void main() {
    vec3 N = normalize(vNormal);
    vec3 view = normalize(uCameraM - vPos);
    if (dot(N, view) < 0.0 && (uRole <= 2 || uRole == 10)) N = -N;

    // Tangent-space normal mapping (2K CC0 photographic normal map)
    vec3 T = vTangent.xyz - N * dot(N, vTangent.xyz);
    float tLen = length(T);
    vec3 n = N;
    vec3 B = vec3(0.0, 1.0, 0.0);
    if (tLen > 1e-4) {
        T /= tLen;
        B = cross(N, T) * (vTangent.w < 0.0 ? -1.0 : 1.0);
        vec3 nMap = texture(uNormalTex, vUv).xyz * 2.0 - 1.0;
        nMap.xy *= uNormalScale;
        n = normalize(T * nMap.x + B * nMap.y + N * max(nMap.z, 0.12));
    }

    // Close-up micro-detail stone/granite normal & grain blending (fades smoothly with distance)
    float camDist = length(vRel);
    float microFade = smoothstep(36.0, 5.5, camDist);
    float microGrain = 0.0;
    if ((uRole == 0 || uRole == 1 || uRole == 10) && microFade > 0.01) {
        vec3 pHi = vPos * 14.0;
        float e = 0.018;
        float c0 = rich(pHi) * 0.65 + rich(vPos * 36.0) * 0.35;
        float cx = rich(pHi + vec3(e, 0.0, 0.0));
        float cy = rich(pHi + vec3(0.0, e, 0.0));
        float cz = rich(pHi + vec3(0.0, 0.0, e));
        vec3 grad = vec3(cx - c0, cy - c0, cz - c0) / e;
        // Project gradient onto tangent plane of n
        vec3 bump = grad - n * dot(grad, n);
        float strength = (uRole == 0 ? 0.055 : (uRole == 10 ? 0.022 : 0.032)) * microFade;
        n = normalize(n - bump * strength);
        microGrain = (c0 - 0.5) * microFade;
    }

    vec4 baseSample = texture(uBaseTex, vUv);
    vec4 mrSample = texture(uMrTex, vUv);
    vec3 albedo = baseSample.rgb * uBaseColor.rgb;
    float rough = clamp(mrSample.g * uRoughness, 0.12, 0.96);
    float metal = clamp(mrSample.b * uMetallic, 0.0, 1.0);
    float ao = clamp(vCol.g, 0.24, 1.0);
    float edgeWear = clamp(vCol.r, 0.0, 1.0);

    // Sculpted basalt / stepped stone blocks / honed veined black marble
    if (uRole == 0 || uRole == 1 || uRole == 2) {
        float slabTone = 0.84 + 0.32 * vCol.b;
        albedo *= slabTone * (1.0 + microGrain * (uRole == 0 ? 0.18 : 0.10));
        if (uRole == 0 || uRole == 1) {
            // Chiseled weathered pale-ash mineral wear along sunlit bevels & sculpted rock ridges
            vec3 wornCol = albedo * 1.65 + vec3(0.058, 0.056, 0.052);
            albedo = mix(albedo, wornCol, edgeWear * (uRole == 0 ? 0.72 : 0.54));
            rough = clamp(rough - edgeWear * (uRole == 0 ? 0.16 : 0.14), 0.28, 0.94);
        } else {
            // Honed black-and-white veined marble console: crisp polished edge catch
            rough = clamp(rough - edgeWear * 0.06, 0.14, 0.38);
        }
    } else if (uRole == 3) {
        // Machined dark titanium (3): crisp metallic edge glints on beveled corners
        vec3 brightMetal = albedo * 1.45 + vec3(0.04);
        albedo = mix(albedo, brightMetal, edgeWear * 0.42);
        rough = clamp(rough - edgeWear * 0.10, 0.16, 0.48);
    } else if (uRole == 7) {
        // Burnished antique-gold / gilded-bronze cathedral inner frame (7):
        // lustrous warm metallic highlights along molded bevels & engraved trim
        vec3 brightGold = albedo * 1.38 + vec3(0.07, 0.052, 0.018);
        albedo = mix(albedo, brightGold, edgeWear * 0.48);
        rough = clamp(rough - edgeWear * 0.12, 0.14, 0.46);
    } else if (uRole == 8) {
        // Wormhole Relay pearl ceramic composite armor: crisp satin-matte aerospace panels
        float panelTone = 0.90 + 0.20 * vCol.b;
        albedo *= panelTone;
        vec3 bevelSheen = albedo * 1.12 + vec3(0.03);
        albedo = mix(albedo, bevelSheen, edgeWear * 0.38);
        rough = clamp(rough - edgeWear * 0.08, 0.22, 0.54);
    } else if (uRole == 9 || uRole == 11 || uRole == 13) {
        // Wormhole Relay dark brushed titanium (9), chrome hardware (11), copper heat-sinks (13)
        vec3 brightMetal = albedo * 1.42 + vec3(0.035);
        albedo = mix(albedo, brightMetal, edgeWear * 0.45);
        rough = clamp(rough - edgeWear * 0.10, 0.14, 0.48);
    } else if (uRole == 10) {
        // Wormhole Relay light architectural honed granite pavers (sunlit pale warm-grey stone)
        float paverTone = 0.90 + 0.20 * vCol.b;
        albedo = mix(albedo, vec3(0.66, 0.665, 0.66), 0.42) * paverTone * (1.0 + microGrain * 0.08);
        vec3 wornGranite = albedo * 1.14 + vec3(0.03);
        albedo = mix(albedo, wornGranite, edgeWear * 0.40);
        rough = clamp(rough - edgeWear * 0.10, 0.34, 0.80);
    }

    if (uRole != 1 && uRole != 10) albedo *= mix(0.75, 1.0, uPower);

    // Direct sun + city shadow
    vec3 col = ggxLight(albedo, metal, rough, n, view, vSun, uSunColor * cityShadow(vPos), 0.0);

    // Sky & ground hemisphere IBL
    float nv = max(dot(n, view), 1e-3);
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * n.y;
    vec3 around = mix(vec3(grey), uSky, 0.45) * (0.26 + 0.38 * upward)
                + vec3(0.14, 0.13, 0.115) * (grey + 0.35 * max(vSun.y, 0.0)) * (1.0 - upward) + 0.022;
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 fa = f0 + (max(vec3(1.0 - rough), f0) - f0) * pow(1.0 - nv, 5.0);
    col += (albedo * (1.0 - metal) * around + surroundings(reflect(-view, n), rough) * fa) * ao;

    // Warm golden-ivory local area illumination + floor specular sheen from the Relays of Dawn Cathedral Portal
    if ((uRole <= 1 || uRole == 7) && (uOpen > 0.001 || uDial > 0.001)) {
        float py = clamp(vPos.y, 1.22, 12.10);
        float halfW = 2.22;
        if (py < 1.98) {
            halfW = mix(1.58, 2.22, (py - 1.22) / (1.98 - 1.22));
        } else if (py > 8.95) {
            float tCurve = clamp((py - 8.95) / (10.85 - 8.95), 0.0, 1.0);
            halfW = 0.62 + (2.22 - 0.62) * sqrt(max(0.0, 1.0 - tCurve * tCurve));
        }
        vec3 portalPt = vec3(clamp(vPos.x, -halfW, halfW), py, 0.0);
        vec3 toP = portalPt - vPos;
        float dist = length(toP);
        vec3 lp = toP / max(dist, 0.05);
        float stepBoost = (uRole == 1) ? 1.80 : (uRole == 7 ? 1.70 : 1.15);
        float atten = 1.0 / (dist * dist * 0.18 + 0.34) * smoothstep(15.5, 1.0, dist);
        float shimmer = 0.93 + 0.07 * sin(uTime * 2.6 + vPos.y * 1.2 + vPos.x * 0.7);
        float portalPow = (0.22 * uDial + 2.45 * uOpen) * uPower * shimmer * stepBoost;
        vec3 portalRad = vec3(2.35, 1.82, 0.98) * portalPow * atten;
        col += ggxLight(albedo, metal, rough, n, view, lp, portalRad, 0.46);

        // Warm golden-ivory specular reflection sheen across the dark basalt threshold steps
        if (uRole == 1 && n.y > 0.55) {
            vec3 refl = reflect(-view, n);
            if (abs(refl.z) > 0.04) {
                float tHit = -vPos.z / refl.z;
                if (tHit > 0.0 && tHit < 18.0) {
                    vec3 hitP = vPos + refl * tHit;
                    float inX = exp(-pow(max(abs(hitP.x) - 2.1, 0.0) * 0.80, 2.0));
                    float inY = smoothstep(0.6, 2.2, hitP.y) * smoothstep(12.2, 7.5, hitP.y);
                    float fresStep = 0.06 + 0.94 * pow(1.0 - nv, 4.0);
                    float sheenRough = mix(0.20, 0.48, rough);
                    float sheen = inX * inY * fresStep * (1.15 - sheenRough) * exp(-dist * 0.14);
                    col += vec3(2.25, 1.78, 0.96) * sheen * (0.16 * uDial + 1.40 * uOpen) * uPower;
                }
            }
        }
    }

    // Cool cyan-blue local area illumination bouncing off the Wormhole Relay ceramic pylons,
    // titanium chassis, copper heat-sinks, and circular granite platform!
    if ((uRole >= 8 && uRole <= 13 && uRole != 12) && (uOpen > 0.001 || uDial > 0.001)) {
        vec3 orbCenter = vec3(0.0, 5.25, 0.0);
        vec3 toOrb = orbCenter - vPos;
        float dist = length(toOrb);
        vec3 lp = toOrb / max(dist, 0.05);
        float atten = 1.0 / (dist * dist * 0.14 + 0.55) * smoothstep(16.5, 1.5, dist);
        float shimmer = 0.94 + 0.06 * sin(uTime * 3.4 - dist * 0.8 + vPos.y * 0.9);
        float roleBoost = (uRole == 10) ? 1.35 : (uRole == 8 ? 1.25 : 1.45);
        float orbPow = (0.28 * uDial + 2.35 * uOpen + 0.85 * uLockFlash) * uPower * shimmer * roleBoost;
        vec3 orbRad = vec3(0.42, 1.48, 2.55) * orbPow * atten;
        col += ggxLight(albedo, metal, rough, n, view, lp, orbRad, 0.40);

        // Cool cyan-blue Fresnel specular reflection sheen across the circular honed granite platform
        if (uRole == 10 && n.y > 0.55) {
            vec3 refl = reflect(-view, n);
            float bProj = dot(orbCenter - vPos, refl);
            if (bProj > 0.0 && bProj < 16.0) {
                vec3 closest = vPos + refl * bProj;
                float dOrb = length(closest - orbCenter);
                float orbSpec = exp(-pow(dOrb / 2.65, 2.0));
                float fresGranite = 0.05 + 0.95 * pow(1.0 - nv, 4.0);
                float sheen = orbSpec * fresGranite * (1.05 - rough * 0.75) * exp(-dist * 0.12);
                col += vec3(0.55, 1.65, 2.65) * sheen * (0.18 * uDial + 1.25 * uOpen) * uPower;
            }
        }
    }

    // Subtle warm golden-ivory glow spill onto the burnished gilded-bronze inner cathedral frame
    if (uRole == 7) {
        float veinGlow = (0.28 + 0.32 * uDial + 0.85 * uOpen + 0.45 * uLockFlash) * uPower;
        col += vec3(0.22, 0.15, 0.05) * veinGlow * (0.40 + 0.60 * edgeWear);
    }

    // Animated emissive inlays (golden inner seams, harmonic lock nodes, step lamps, relay cyan coils)
    float hNorm = clamp((vPos.y - 1.18) / 11.2, 0.0, 1.0);
    float dialReach = float(uLocks) / 7.0;
    float openSurge = uOpen > 0.001 ? clamp(uAge / 0.65, 0.0, 1.0) : 0.0;
    float veinReach = max(dialReach, openSurge);
    float veinActive = 1.0 - smoothstep(veinReach - 0.08, veinReach + 0.02, hNorm);

    vec3 glow = uEmissive * uEmissiveStrength;
    if (uRole == 4) {
        float pulse = 0.92 + 0.08 * sin(uTime * 3.5 - hNorm * 8.0);
        float intensity = 0.60 + veinActive * (0.55 * uDial + 2.35 * uOpen + 1.2 * uLockFlash);
        glow = vec3(2.85, 2.28, 1.22) * intensity * pulse;
    } else if (uRole == 5) {
        bool on = uLocks > 0 || uOpen > 0.05;
        glow = (on ? vec3(3.05, 2.25, 0.92) * (0.88 + 0.12 * sin(uTime * 4.0 + vPos.y))
                   : vec3(0.32, 0.22, 0.08)) + vec3(4.0, 3.0, 1.4) * uLockFlash;
    } else if (uRole == 6) {
        glow = vec3(1.85, 1.45, 0.92) * (0.40 + 0.55 * uNight + 0.85 * uOpen);
    } else if (uRole == 12) {
        float wave = 0.84 + 0.16 * sin(uTime * 5.2 - vPos.y * 2.4);
        float coilPow = 0.65 + 0.75 * uDial + 2.45 * uOpen + 1.35 * uLockFlash;
        glow = vec3(0.22, 1.72, 3.65) * coilPow * wave;
    }
    col += glow * uPower;
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// ---------------------------------------------------------------------------------------------
// Semi-transparent cyan-glass holographic console screen shader (blended over the scene).

const char* kHoloFs = R"(
in vec3 vRel; in vec3 vPos; in vec3 vRest; in vec3 vNormal; in vec3 vSun; in vec2 vUv;
flat in float vKind; flat in float vAux;
uniform vec3 uCameraM;
uniform int uLocks;
uniform int uKeys[7];
uniform float uOpen, uDial, uDome, uPower;
out vec4 oCol;

float hash11(float p) { return fract(sin(p * 127.1 + 31.7) * 43758.5453); }

void main() {
    int kind = int(vKind + 0.5);
    vec3 n = normalize(vNormal);
    vec3 view = normalize(uCameraM - vPos);
    float fres = pow(1.0 - abs(dot(n, view)), 2.4);

    vec3 col = vec3(0.0);
    float alpha = 0.0;

    if (kind == 18) {
        // Translucent cyan-glass holographic tablet panel with crisp readable UI header & data rows.
        vec2 uv = vUv;
        // Rounded glass panel border
        vec2 q = abs(uv - 0.5) - vec2(0.455, 0.465);
        float edgeD = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);
        float rim = smoothstep(-0.018, 0.004, edgeD) * (1.0 - smoothstep(0.008, 0.024, edgeD));

        // Crisp top header strip & bright geometric code glyphs ("K49-X2M-7" look)
        float headerBand = smoothstep(0.81, 0.825, uv.y) * (1.0 - smoothstep(0.94, 0.955, uv.y))
                         * step(0.08, uv.x) * step(uv.x, 0.92);
        float glyphCol = floor(uv.x * 16.0);
        float glyphIn = smoothstep(0.18, 0.28, fract(uv.x * 16.0)) * (1.0 - smoothstep(0.72, 0.82, fract(uv.x * 16.0)));
        float glyphY = smoothstep(0.845, 0.855, uv.y) * (1.0 - smoothstep(0.915, 0.925, uv.y));
        float glyphMask = glyphIn * glyphY * step(0.12, uv.x) * step(uv.x, 0.88) * step(0.22, hash11(glyphCol + 3.0));
        float divider = smoothstep(0.006, 0.001, abs(uv.y - 0.795)) * step(0.08, uv.x) * step(uv.x, 0.92);

        // Structured horizontal holographic data rows (middle section) with status pills
        float inRows = step(0.18, uv.y) * step(uv.y, 0.76);
        float rowIdx = floor((uv.y - 0.18) / 0.058);
        float rowF = fract((uv.y - 0.18) / 0.058);
        float rowThin = smoothstep(0.10, 0.22, rowF) * (1.0 - smoothstep(0.42, 0.54, rowF)) * inRows;
        float rowSep = smoothstep(0.06, 0.0, rowF) * inRows * step(0.10, uv.x) * step(uv.x, 0.90);
        float barEnd = 0.38 + 0.34 * hash11(rowIdx + 11.0);
        float leftBar = rowThin * step(0.14, uv.x) * step(uv.x, barEnd);
        float leftDot = smoothstep(0.18, 0.30, rowF) * (1.0 - smoothstep(0.44, 0.56, rowF)) * inRows
                      * step(0.095, uv.x) * step(uv.x, 0.122);
        float rightPill = rowThin * step(0.78, uv.x) * step(uv.x, 0.885);

        // Subtle glass scanlines, cyan tint & crisp optical glass specular reflection sheen
        float scan = 0.94 + 0.06 * sin(uv.y * 190.0);
        vec3 hSun = normalize(vSun + view);
        float specGlass = pow(max(dot(n, hSun), 0.0), 96.0) * 1.45;
        float diagSheen = exp(-pow((uv.x * 0.72 + uv.y * 0.58 - 0.82) / 0.14, 2.0)) * (0.28 + 0.45 * fres);
        vec3 skyRefl = mix(vec3(0.45, 0.72, 0.92), uSky * 1.35 + vec3(0.18), 0.55) * (fres * 0.65 + diagSheen * 0.48);
        vec3 glassTint = vec3(0.07, 0.34, 0.46) * (0.52 + 0.62 * fres) * scan + skyRefl + uSunColor * specGlass;
        vec3 uiCyan = vec3(0.55, 1.65, 2.05);
        vec3 uiWhite = vec3(1.65, 2.25, 2.45);
        vec3 uiGreen = vec3(0.35, 1.85, 1.25);

        float uiStrength = (0.88 + 0.25 * uOpen) * uPower;
        col = glassTint
            + uiCyan * (headerBand * 0.28 + divider * 0.85 + leftBar * 0.65 + rowSep * 0.18 + rim * 1.25) * uiStrength
            + uiWhite * (glyphMask * 1.00 + leftDot * 0.78) * uiStrength
            + uiGreen * (rightPill * 0.82) * uiStrength;

        float uiAlpha = clamp(glyphMask * 0.62 + leftBar * 0.46 + rightPill * 0.52 + divider * 0.46 + rim * 0.68 + diagSheen * 0.18, 0.0, 0.70);
        alpha = clamp(0.34 + 0.30 * fres + uiAlpha, 0.28, 0.90);
    } else if (kind == 22) {
        // Crisp glowing cyan rim around the glass tablet.
        col = vec3(0.45, 1.65, 2.15) * (0.95 + 0.30 * uOpen) * uPower;
        alpha = 0.82;
    } else if (kind == 17) {
        int slot = int(vAux + 0.5);
        bool filled = uKeys[slot] >= 0 || slot < uLocks;
        col = (filled ? vec3(1.85, 2.35, 2.65) : vec3(0.30, 0.95, 1.25)) * uPower;
        alpha = filled ? 0.90 : 0.45;
    } else if (kind == 11) {
        int symbol = int(vAux + 0.5);
        bool pressed = false;
        for (int i = 0; i < 7; ++i) pressed = pressed || uKeys[i] == symbol;
        col = (pressed ? vec3(2.35, 1.95, 0.85) : vec3(0.28, 0.88, 1.15)) * uPower;
        alpha = pressed ? 0.88 : 0.32;
    } else if (kind == 12) {
        float pulse = 0.82 + 0.18 * sin(uTime * (2.0 + 4.0 * uDial));
        col = vec3(0.55, 1.85, 2.35) * (0.45 + uDome * pulse) * uPower;
        alpha = 0.75;
    }
    oCol = vec4(haze(col, length(vRel)), alpha);
})";

// ---------------------------------------------------------------------------------------------
// Open Prismatic Arch: hexagonal golden-amber prismatic light curtain with twin translucent
// vertical light pillars parting from the center and glowing hexagonal rim.

const char* kPrismaticGlsl = R"(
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
float prismaticFbm(vec3 p) {
    float v = 0.0, a = 0.52;
    for (int i = 0; i < 4; ++i) {
        v += a * smoothNoise(p);
        p = p * 2.07 + vec3(13.7, -7.3, 5.1);
        a *= 0.50;
    }
    return v;
}
float prismaticThreads(vec2 p, float t) {
    // Domain-warped organic swirling mist tendrils
    float wx = prismaticFbm(vec3(p.x * 0.85, p.y * 0.45 - t * 0.32, t * 0.14)) - 0.5;
    float wy = prismaticFbm(vec3(p.x * 0.85 + 5.2, p.y * 0.45 - t * 0.38, t * 0.16 + 2.7)) - 0.5;
    vec2 q = p + vec2(wx * 1.35, wy * 0.85);
    float n1 = prismaticFbm(vec3(q.x * 1.75, q.y * 0.55 - t * 0.48, t * 0.20));
    float n2 = prismaticFbm(vec3(q.x * 3.6 + n1 * 1.5, q.y * 0.95 - t * 0.72, t * 0.28 + 4.3));
    float ridge = 1.0 - abs(n1 * 2.0 - 1.0);
    float wisp = pow(clamp(ridge, 0.0, 1.0), 2.1) * 0.62 + pow(clamp(n2, 0.0, 1.0), 1.8) * 0.58;
    return clamp(wisp, 0.0, 1.35);
}
)";

const char* kSurfaceVs = R"(
layout(location=0) in vec2 aGrid;
uniform float uTime, uRippleAge;
uniform vec2 uRippleAt;
out vec3 vRel; out vec3 vPos; out vec3 vN; out vec2 vLocal;
void main() {
    // aGrid.x in [-1, 1] across cathedral aperture (-2.38..2.38),
    // aGrid.y in [0, 1] from threshold sill (1.18) through split-crown cleft (10.85..12.20) up into sky shimmer (19.80).
    float x = aGrid.x * 2.38;
    float y = mix(1.18, 19.80, aGrid.y);
    float ripple = 0.0;
    if (uRippleAge < 4.0) {
        float d = length(vec2(x, y - 5.5) - uRippleAt) - uRippleAge * 2.6;
        ripple = 0.04 * exp(-uRippleAge * 1.4) * sin(d * 8.0) * exp(-d * d * 1.1);
    }
    float z = 0.016 * sin(x * 2.4 + uTime * 1.2) * sin(clamp((y - 1.18) / 11.5, 0.0, 1.0) * 3.14159) + ripple;
    vPos = vec3(x, y, z);
    vN = normalize(vec3(-0.03 * cos(x * 2.4 + uTime * 1.2), 0.0, -1.0));
    vLocal = vec2(aGrid.x, aGrid.y);
    vRel = placed(vPos);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kSurfaceFs = R"(
in vec3 vRel; in vec3 vPos; in vec3 vN; in vec2 vLocal;
uniform sampler2D uScene, uSceneDepth;
uniform vec2 uViewport;
uniform vec3 uCameraM, uCamRight, uCamUp, uSunL;
uniform float uAge, uClosing;
out vec4 oCol;

// Ethereal prismatic-iridescent aurora tint (pastel cyan, pearl-violet, champagne-gold)
vec3 auroraSpectrum(float phase) {
    vec3 c0 = vec3(0.62, 1.52, 1.98);  // glacial cyan-aqua
    vec3 c1 = vec3(1.52, 0.78, 1.68);  // soft aurora magenta-violet
    vec3 c2 = vec3(2.05, 1.72, 0.92);  // warm sunlit dawn gold
    vec3 c3 = vec3(0.88, 1.78, 1.48);  // pale emerald-mint aurora
    float p = fract(phase) * 4.0;
    if (p < 1.0) return mix(c0, c1, smoothstep(0.0, 1.0, p));
    if (p < 2.0) return mix(c1, c2, smoothstep(0.0, 1.0, p - 1.0));
    if (p < 3.0) return mix(c2, c3, smoothstep(0.0, 1.0, p - 2.0));
    return mix(c3, c0, smoothstep(0.0, 1.0, p - 3.0));
}

void main() {
    // Clip cleanly to the exact Relays of Dawn Cathedral Arch aperture + open split-crown sky plume:
    // Sill y=1.18 (halfW=1.62) -> 45-deg lower bevel to y=1.98 (halfW=2.28) -> vertical jambs to y=8.95 ->
    // quarter-ellipse shoulder curve to y=10.85 (halfW=0.64) -> open split-crown cleft (10.85..12.20, halfW=0.64) ->
    // gently flaring ethereal aurora sky shimmer rising to y=19.80.
    float x = vPos.x;
    float y = vPos.y;
    if (y < 1.18 || y > 19.80) discard;

    float halfW = 2.28;
    float skyMask = 0.0;
    if (y < 1.98) {
        halfW = mix(1.62, 2.28, (y - 1.18) / (1.98 - 1.18));
    } else if (y <= 8.95) {
        halfW = 2.28;
    } else if (y <= 10.85) {
        float tCurve = (y - 8.95) / (10.85 - 8.95);
        halfW = 0.64 + (2.28 - 0.64) * sqrt(max(0.0, 1.0 - tCurve * tCurve));
    } else if (y <= 12.20) {
        halfW = 0.64;
    } else {
        skyMask = clamp((y - 12.20) / (19.80 - 12.20), 0.0, 1.0);
        halfW = mix(0.64, 1.48, pow(skyMask, 0.82));
    }

    float ax = abs(x);
    if (ax > halfW) discard;

    float openT = clamp(uAge / 1.5, 0.0, 1.0);
    float smoothOpen = openT * openT * (3.0 - 2.0 * openT) * (1.0 - clamp(uClosing, 0.0, 1.0));
    if (smoothOpen < 0.005) discard;

    float dSide = halfW - ax;
    float dSill = y - 1.18;
    float xNorm = ax / max(halfW, 0.15);
    float inArch = 1.0 - smoothstep(10.6, 12.4, y);
    float skyFade = 1.0 - smoothstep(0.0, 1.0, pow(skyMask, 0.78));
    // Soft horizontal feathering ONLY above the split crown so the rising sky shimmer has zero hard edges
    float skyEdgeFeather = mix(1.0, smoothstep(1.0, 0.18, xNorm), smoothstep(12.0, 12.7, y));

    // Silky vertical aurora-like light curtains rising upward through the cathedral arch & split crown
    float t = uTime;
    float sway = (prismaticFbm(vec3(x * 0.65, y * 0.18 - t * 0.28, t * 0.10)) - 0.5) * 0.68;
    float wx = x + sway * (0.45 + 0.55 * skyMask);

    // Tall vertical fluted light ribbons (stretched vertically like real aurora borealis curtains!)
    float cur1 = prismaticFbm(vec3(wx * 2.15, y * 0.22 - t * 0.52, t * 0.14));
    float cur2 = prismaticFbm(vec3(wx * 4.40 + cur1 * 1.4, y * 0.34 - t * 0.78, t * 0.22 + 3.7));
    float cur3 = prismaticFbm(vec3(wx * 8.20 - cur2 * 1.1, y * 0.52 - t * 1.05, t * 0.30 + 8.1));
    float ribbon1 = pow(clamp(1.0 - abs(cur1 * 2.0 - 1.0), 0.0, 1.0), 1.85);
    float ribbon2 = pow(clamp(1.0 - abs(cur2 * 2.0 - 1.0), 0.0, 1.0), 2.25);
    float verticalStreams = clamp(0.46 * ribbon1 + 0.42 * ribbon2 + 0.28 * cur3, 0.0, 1.35);

    // Central luminous energy channel rising cleanly from threshold sill straight through the split crown!
    float cleftChannel = exp(-pow(wx / (0.62 + 0.35 * skyMask), 2.0));
    float archFill = (0.42 + 0.58 * verticalStreams) * inArch;

    // Subtle prismatic iridescence woven into the vertical ribbons (stronger in upper arch & sky plume)
    float specPhase = wx * 0.58 + cur1 * 1.35 + y * 0.055 - t * 0.18;
    vec3 prismCol = auroraSpectrum(specPhase);
    vec3 prismCol2 = auroraSpectrum(specPhase + 0.38 + cur2 * 0.45);
    vec3 iriCol = mix(prismCol, prismCol2, clamp(ribbon2, 0.0, 1.0));

    // Radiant golden-white / pearlescent ivory cathedral veil core
    vec3 warmGold = vec3(2.35, 1.78, 0.92);
    vec3 ivoryWhite = vec3(2.65, 2.58, 2.42);

    float iriWeight = mix(0.28, 0.68, smoothstep(4.5, 13.8, y)) * (0.45 + 0.55 * ribbon2);
    vec3 veilBaseCol = mix(warmGold, ivoryWhite, clamp(0.48 + 0.38 * cleftChannel + 0.24 * ribbon1, 0.0, 1.0));
    vec3 veilCol = mix(veilBaseCol, iriCol * 1.48, clamp(iriWeight, 0.0, 0.72));

    // Warm sunlit golden-white rim glow kissing the inner gilded-bronze frame & pooling at the sill
    float rimGlow = (exp(-dSide * 5.6) * 0.82 + exp(-dSide * 18.0) * 1.45) * inArch;
    float sillBloom = exp(-dSill * 1.65) * (0.72 + 0.45 * cur1) * inArch;
    float sillLine = exp(-dSill * 7.5) * 1.25 * inArch;

    // Sky aurora plume above the split crown: silky vertical iridescent ribbons fading gracefully into sky
    float skyPlume = (0.34 + 0.92 * verticalStreams) * (0.48 + 0.52 * cleftChannel) * skyFade * skyEdgeFeather;

    float bodyDensity = mix(skyPlume * 0.82,
                            (archFill * 0.56 + cleftChannel * (0.28 + 0.42 * ribbon1) + sillBloom * 0.52),
                            inArch);
    float veilAlpha = clamp((bodyDensity * 0.68 + rimGlow * 0.36 + sillLine * 0.38) * skyEdgeFeather, 0.0, 0.88) * smoothOpen;
    if (veilAlpha < 0.004) discard;

    // Subtle atmospheric shimmer refraction of the scene behind
    vec2 uv = gl_FragCoord.xy / uViewport;
    vec2 bend = vec2((cur1 - 0.5) * 0.0048, (cur2 - 0.5) * 0.0032) * (0.35 + 0.65 * inArch) * skyFade;
    vec2 bent = clamp(uv + bend, vec2(0.001), vec2(0.999));
    if (texture(uSceneDepth, bent).r > gl_FragCoord.z) bent = uv;
    vec3 behind = texture(uScene, bent).rgb;

    vec3 emission = veilCol * (bodyDensity * 1.08 + skyPlume * 0.42 * (1.0 - inArch))
                  + vec3(2.45, 1.98, 1.10) * (rimGlow * 0.72 + sillLine * 0.78);
    vec3 finalCol = mix(behind * vec3(1.06, 1.03, 0.96) + emission * 0.68, emission, clamp(veilAlpha * 0.80, 0.0, 0.76));
    oCol = vec4(haze(finalCol, length(vRel)), clamp(veilAlpha, 0.0, 0.90));
})";

// ---------------------------------------------------------------------------------------------
// Open Wormhole Relay: suspended 3D cosmic gravitational lensing orb with swirling deep-space
// stars, luminous blue-gold Einstein photon halo, and subtle electric energy arcs climbing from
// the 3 inner pylon coils toward the focal orb.

const char* kRelaySurfaceVs = R"(
layout(location=0) in vec3 aUnit;
uniform float uAge, uClosing, uCentreY;
out vec3 vRel; out vec3 vPos; out vec3 vN; out vec3 vUnit;
void main() {
    float openT = clamp(uAge / 1.1, 0.0, 1.0);
    float s = openT * openT * (3.0 - 2.0 * openT) * (1.0 - clamp(uClosing, 0.0, 1.0));
    float radius = 2.68 * max(s, 0.01);
    vPos = vec3(0.0, uCentreY, 0.0) + aUnit * radius;
    vN = aUnit;
    vUnit = aUnit;
    vRel = placed(vPos);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kRelaySurfaceFs = R"(
in vec3 vRel; in vec3 vPos; in vec3 vN; in vec3 vUnit;
uniform sampler2D uScene, uSceneDepth;
uniform vec2 uViewport;
uniform vec3 uCameraM, uCamRight, uCamUp, uSunL;
uniform float uAge, uClosing;
out vec4 oCol;

float starLayer(vec3 d, float scale, float thresh) {
    vec3 p = d * scale;
    ivec3 cell = ivec3(floor(p));
    vec3 f = fract(p) - 0.5;
    float h = cornerValue(cell);
    if (h < thresh) return 0.0;
    vec3 jitter = vec3(cornerValue(cell + ivec3(17, 3, 9)),
                       cornerValue(cell + ivec3(5, 29, 13)),
                       cornerValue(cell + ivec3(23, 11, 31))) - 0.5;
    float dist = length(f - jitter * 0.55);
    float twinkle = 0.72 + 0.28 * sin(uTime * (2.5 + h * 6.0) + h * 40.0);
    return smoothstep(0.16, 0.015, dist) * twinkle * ((h - thresh) / (1.0 - thresh));
}

void main() {
    float openT = clamp(uAge / 1.1, 0.0, 1.0);
    float smoothOpen = openT * openT * (3.0 - 2.0 * openT) * (1.0 - clamp(uClosing, 0.0, 1.0));
    if (smoothOpen < 0.005) discard;

    vec3 view = normalize(uCameraM - vPos);
    vec3 n = normalize(vN);
    float facing = max(dot(n, view), 0.0);
    // Screen-projected normalized radius rho in [0, 1]: 0 at sphere center, 1 at outer halo edge.
    float rho = sqrt(max(0.0, 1.0 - facing * facing));

    vec2 uv = gl_FragCoord.xy / uViewport;
    vec2 radial2 = vec2(dot(n, uCamRight), dot(n, uCamUp));
    float rLen = length(radial2);
    vec2 radialDir = rLen > 1e-4 ? radial2 / rLen : vec2(0.0, 1.0);

    float angle = atan(radialDir.y, radialDir.x);
    float swirl = smoothNoise(vec3(cos(angle) * 2.6, sin(angle) * 2.6, uTime * 0.48));
    float swirl2 = smoothNoise(vec3(cos(angle * 2.0 + uTime * 0.35) * 3.0, sin(angle * 2.0 - uTime * 0.30) * 3.0, uTime * 0.65));

    // Inner gravitational lensing orb (rho < 0.77) + outer luminous blue-gold Einstein photon halo (0.77..1.0).
    float orbMask = 1.0 - smoothstep(0.745, 0.785, rho);
    float orbR = clamp(rho / 0.77, 0.0, 1.0);

    // Smooth optical gravitational lensing distortion (strictly zero at center to avoid pinch,
    // clean Einstein magnification & subtle chromatic dispersion toward the limb).
    float deflect = (0.052 * pow(orbR, 2.5)) * orbMask;
    vec2 bent = clamp(uv - radialDir * deflect, vec2(0.002), vec2(0.998));
    vec2 bentR = clamp(uv - radialDir * (deflect * 1.08), vec2(0.002), vec2(0.998));
    vec2 bentB = clamp(uv - radialDir * (deflect * 0.92), vec2(0.002), vec2(0.998));
    vec3 lensed = vec3(texture(uScene, bentR).r, texture(uScene, bent).g, texture(uScene, bentB).b);

    // Swirling deep-space cosmic core & crisp pinpoint stars visible inside the gravitational lens.
    vec3 rDir = normalize(refract(-view, n, 0.84));
    float spin = uTime * 0.14 + (1.0 - orbR) * 1.65;
    float cs = cos(spin), sn = sin(spin);
    vec3 cosmicDir = normalize(vec3(rDir.x * cs - rDir.z * sn, rDir.y, rDir.x * sn + rDir.z * cs));
    float neb1 = prismaticFbm(cosmicDir * 3.4 + vec3(0.0, uTime * 0.10, 0.0));
    float neb2 = prismaticFbm(cosmicDir * 6.8 - vec3(uTime * 0.12, 0.0, uTime * 0.08));
    float stars = starLayer(cosmicDir, 18.0, 0.84) * 1.85 + starLayer(cosmicDir, 34.0, 0.88) * 1.25;
    vec3 deepSpace = mix(vec3(0.012, 0.032, 0.090), vec3(0.07, 0.24, 0.52), smoothstep(0.25, 0.78, neb1))
                   + vec3(0.14, 0.44, 0.78) * pow(clamp(neb2, 0.0, 1.0), 2.2) * 0.62
                   + vec3(0.55, 0.38, 0.14) * smoothstep(0.58, 0.86, neb1 * neb2 * 2.1) * 0.55
                   + vec3(1.85, 2.05, 2.45) * stars;

    // Blend lensed real-world glass refraction near the limb with the rich deep-space starfield core.
    float coreDepth = (1.0 - smoothstep(0.16, 0.86, orbR)) * 0.68 + 0.16 * (1.0 - orbR);
    vec3 orbCol = mix(lensed * (0.92 + 0.10 * (1.0 - orbR)), deepSpace, coreDepth);
    // Crisp glassy Fresnel rim & sunlit upper-right optical specular glint on the lens sphere.
    float fresnel = pow(orbR, 3.6);
    vec3 hSun = normalize(normalize(uSunL) + view);
    float sunSpec = pow(max(dot(n, hSun), 0.0), 120.0) * 1.85;
    float softGlint = pow(max(dot(n, hSun), 0.0), 20.0) * 0.20;
    orbCol += vec3(0.32, 0.86, 1.40) * fresnel * 0.88
            + vec3(1.45, 1.55, 1.70) * (sunSpec + softGlint) * orbMask
            + vec3(1.75, 2.00, 2.40) * stars * (1.0 - orbR * 0.45) * 0.60;

    // Crisp bright cyan-white inner photon ring at rho ~ 0.765.
    float innerRing = exp(-pow((rho - 0.765) / 0.017, 2.0));
    // Luminous blue-cyan & warm pale-gold Einstein photon halo at rho ~ 0.835.
    float outerRing = exp(-pow((rho - 0.835) / 0.042, 2.0)) * (0.82 + 0.32 * swirl);
    float goldFilament = exp(-pow((rho - 0.815) / 0.028, 2.0)) * (0.40 + 0.60 * swirl2);
    float outerMist = exp(-pow((rho - 0.825) / 0.11, 2.0)) * 0.34;

    vec3 cyanHalo = vec3(0.24, 1.28, 2.55);
    vec3 goldHalo = vec3(1.85, 1.24, 0.42);
    vec3 innerHalo = vec3(1.15, 1.85, 2.45);
    vec3 haloLight = innerHalo * (innerRing * 1.15)
                   + mix(cyanHalo, goldHalo, clamp(goldFilament * 0.52, 0.0, 0.55)) * (outerRing * 1.12 + outerMist);

    if (orbMask > 0.01) {
        vec3 col = mix(haloLight, orbCol + haloLight * 0.85, orbMask);
        oCol = vec4(haze(col, length(vRel)), clamp(orbMask + (innerRing + outerRing + outerMist) * 0.95, 0.0, 1.0) * smoothOpen);
    } else {
        float alpha = clamp((outerRing * 0.88 + outerMist * 0.65) * (1.0 - smoothstep(0.935, 1.0, rho)), 0.0, 1.0) * smoothOpen;
        if (alpha < 0.004) discard;
        oCol = vec4(haze(haloLight, length(vRel)), alpha);
    }
})";

// Subtle electric energy arcs climbing from the 3 inner pylon coil bays toward the focal orb.
const char* kRelayArcVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aSide;
layout(location=2) in vec3 aParam;  // x = u along arc [0..1], y = v across [-1..1], z = arc seed
uniform float uTime, uAge, uClosing;
out vec3 vRel; out vec3 vParam; out float vOpen;
void main() {
    float openT = clamp(uAge / 1.1, 0.0, 1.0);
    vOpen = openT * openT * (3.0 - 2.0 * openT) * (1.0 - clamp(uClosing, 0.0, 1.0));
    float u = aParam.x;
    float s = aParam.z;
    float env = sin(u * 3.14159265);
    float j1 = sin(u * 14.0 - uTime * 9.5 + s * 7.3) * 0.14;
    float j2 = sin(u * 27.0 - uTime * 15.0 + s * 13.1) * 0.06;
    float width = (0.042 + 0.022 * sin(u * 10.0 - uTime * 6.0 + s)) * (0.45 + 0.55 * env);
    vec3 p = aPos + aSide * (aParam.y * width + (j1 + j2) * env) + vec3(0.0, cos(u * 11.0 - uTime * 7.5 + s * 5.0) * 0.09 * env, 0.0);
    vRel = placed(p);
    vParam = aParam;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kRelayArcFs = R"(
in vec3 vRel; in vec3 vParam; in float vOpen;
out vec4 oCol;
void main() {
    if (vOpen < 0.01) discard;
    float u = vParam.x;
    float v = abs(vParam.y);
    float s = vParam.z;
    float core = exp(-v * v * 11.0);
    float glow = exp(-v * v * 2.6) * 0.45;
    float pulse = 0.55 + 0.45 * sin(u * 9.0 - uTime * 11.0 + s * 5.7);
    float flicker = 0.55 + 0.45 * sin(uTime * 13.0 + s * 19.3) * sin(uTime * 5.3 + s * 7.1);
    float ends = smoothstep(0.0, 0.12, u) * smoothstep(1.0, 0.86, u);
    float intensity = (core + glow) * pulse * flicker * ends * vOpen * 0.85;
    vec3 col = mix(vec3(0.28, 1.25, 2.45), vec3(1.65, 2.15, 2.55), core * 0.82) * intensity;
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

const char* kLightVs = R"(#version 450 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    gl_Position = vec4(p, 0.0, 1.0);
})";

const char* kLightFs = R"(
uniform sampler2D uScene, uSceneDepth;
uniform vec2 uViewport, uProj;
uniform vec3 uCameraM, uCamRight, uCamUp, uCamFwd, uLightColor;
uniform float uNearM, uGlow, uCentreY, uTime;
out vec4 oCol;
void main() {
    vec2 uv = gl_FragCoord.xy / uViewport;
    float depth = texture(uSceneDepth, uv).r;
    if (depth <= 0.0) discard;
    float ahead = uNearM / depth;
    if (ahead > 260.0) discard;
    vec2 ndc = uv * 2.0 - 1.0;
    vec3 pos = uCameraM + uCamRight * (ndc.x * ahead / uProj.x) + uCamUp * (ndc.y * ahead / uProj.y) + uCamFwd * ahead;
    vec3 source = vec3(clamp(pos.x, -2.0, 2.0), clamp(pos.y, 1.5, 11.2), 0.0);
    vec3 to = source - pos;
    float d2 = dot(to, to);
    vec3 n = normalize(cross(dFdx(pos), dFdy(pos)));
    if (dot(n, uCameraM - pos) < 0.0) n = -n;
    float facing = clamp(dot(n, normalize(to)) * 0.75 + 0.25, 0.0, 1.0);
    float power = uGlow * 44.0 / (d2 + 10.0) * (1.0 - smoothstep(50.0, 95.0, sqrt(d2)));
    float shimmer = 0.75 + 0.35 * prismaticThreads(pos.xz * 0.45, uTime);
    vec3 scene = texture(uScene, uv).rgb;
    float luma = dot(scene, vec3(0.3, 0.5, 0.2));
    vec3 albedo = clamp(scene / (luma + 0.06) * 0.26, 0.03, 0.7);
    oCol = vec4(albedo * uLightColor * power * facing * shimmer, 1.0);
})";

constexpr int kCurtainCols = 64, kCurtainRows = 64;

void uploadSolidMesh(const std::vector<GateVertex>& verts, GLuint& vao, GLuint& vbo, GLsizei& count) {
    count = GLsizei(verts.size());
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(GateVertex)), verts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, px)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, nx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, u)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(GateVertex), reinterpret_cast<void*>(offsetof(GateVertex, kind)));
}

std::vector<float> buildUnitSphere(int slices, int stacks) {
    std::vector<float> out;
    out.reserve(size_t(slices) * stacks * 18);
    auto pt = [&](int i, int j, float v[3]) {
        const double phi = kPi * double(j) / stacks;
        const double theta = 2.0 * kPi * double(i) / slices;
        v[0] = float(std::sin(phi) * std::cos(theta));
        v[1] = float(std::cos(phi));
        v[2] = float(std::sin(phi) * std::sin(theta));
    };
    for (int j = 0; j < stacks; ++j) {
        for (int i = 0; i < slices; ++i) {
            float a[3], b[3], c[3], d[3];
            pt(i, j, a);
            pt(i + 1, j, b);
            pt(i + 1, j + 1, c);
            pt(i, j + 1, d);
            out.insert(out.end(), {a[0], a[1], a[2], c[0], c[1], c[2], b[0], b[1], b[2],
                                   a[0], a[1], a[2], d[0], d[1], d[2], c[0], c[1], c[2]});
        }
    }
    return out;
}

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

struct GlbVertex {
    float px, py, pz;
    float nx, ny, nz;
    float tx, ty, tz, tw;
    float u, v;
    float cr, cg, cb, ca;
};

GLuint makeSolidPixelTex(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    GLuint t = 0;
    const uint8_t rgba[4] = {r, g, b, a};
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

GLuint uploadGlbTexture(const Image& img, bool srgb) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    const GLsizei levels = GLsizei(std::floor(std::log2(double(std::max(img.width, img.height))))) + 1;
    glTexStorage2D(GL_TEXTURE_2D, levels, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, img.width, img.height);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img.width, img.height, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, 8.0f);
    return t;
}

struct RelayArcVertex {
    float px, py, pz;
    float sx, sy, sz;
    float u, v, seed;
};

std::vector<RelayArcVertex> buildRelayArcs() {
    std::vector<RelayArcVertex> out;
    const dvec3 up(0, 1, 0);
    const dvec3 orbCenter(0.0, kGateCentreHeightM, 0.0);
    // 3 pylons at 120 deg, 3 slender energy arcs per pylon climbing from the inner coil bay to the focal orb.
    const double startFrac[3] = {0.28, 0.44, 0.60};
    const double endYOff[3] = {-0.85, 0.10, 0.95};
    constexpr int kSegs = 22;

    for (int k = 0; k < 3; ++k) {
        const double a = 2.0 * kPi * k / 3.0;
        const dvec3 outDir(std::sin(a), 0.0, std::cos(a));
        const dvec3 right(std::cos(a), 0.0, -std::sin(a));
        const dvec3 pBase = outDir * 5.62 + up * 2.28;
        const dvec3 pTip = outDir * 2.32 + up * 10.75;
        const dvec3 armAxis = normalize(pTip - pBase);
        const double armLen = length(pTip - pBase);
        dvec3 armOut = normalize(cross(right, armAxis));
        if (dot(armOut, outDir) < 0.0) armOut = -armOut;

        for (int j = 0; j < 3; ++j) {
            const float seed = float(k * 3 + j + 1);
            const dvec3 p0 = pBase + armAxis * (armLen * startFrac[j]) - armOut * 0.68;
            const dvec3 toCenter = normalize(orbCenter + up * endYOff[j] - p0);
            const dvec3 p2 = orbCenter - toCenter * 2.08 + up * (endYOff[j] * 0.65);
            const dvec3 mid = (p0 + p2) * 0.5 + up * (0.35 + 0.18 * (j - 1)) + right * (0.14 * (j - 1));
            const dvec3 chord = normalize(p2 - p0);
            const dvec3 sideA = normalize(cross(chord, up));
            const dvec3 sideB = normalize(cross(chord, sideA));

            // Emit 2 orthogonal ribbon planes per arc so it reads crisply from every viewing angle.
            for (const dvec3& side : {sideA, sideB}) {
                for (int s = 0; s < kSegs; ++s) {
                    const double u0 = double(s) / kSegs, u1 = double(s + 1) / kSegs;
                    auto bez = [&](double u) {
                        const double iu = 1.0 - u;
                        return p0 * (iu * iu) + mid * (2.0 * iu * u) + p2 * (u * u);
                    };
                    const dvec3 q0 = bez(u0), q1 = bez(u1);
                    auto push = [&](const dvec3& p, double u, float v) {
                        out.push_back({float(p.x), float(p.y), float(p.z), float(side.x), float(side.y), float(side.z), float(u), v, seed});
                    };
                    push(q0, u0, -1.0f);
                    push(q1, u1, -1.0f);
                    push(q1, u1, 1.0f);
                    push(q0, u0, -1.0f);
                    push(q1, u1, 1.0f);
                    push(q0, u0, 1.0f);
                }
            }
        }
    }
    return out;
}

int materialRoleFromName(const std::string& name) {
    if (name.find("relay_ceramic") != std::string::npos) return 8;
    if (name.find("relay_titanium") != std::string::npos) return 9;
    if (name.find("relay_granite") != std::string::npos) return 10;
    if (name.find("relay_chrome") != std::string::npos) return 11;
    if (name.find("relay_coil") != std::string::npos) return 12;
    if (name.find("relay_copper") != std::string::npos) return 13;
    if (name.find("steps") != std::string::npos) return 1;
    if (name.find("console_stone") != std::string::npos) return 2;
    if (name.find("titanium") != std::string::npos) return 3;
    if (name.find("gold_vein") != std::string::npos) return 4;
    if (name.find("gold_node") != std::string::npos) return 5;
    if (name.find("lamp") != std::string::npos) return 6;
    if (name.find("bronze_trim") != std::string::npos) return 7;
    return 0;
}

}  // namespace

GateRenderer::GateRenderer(const std::string& assetsDirectory) {
    const std::string version = "#version 450 core\n";
    solidProgram_ = siteProgram("gate", kSolidVs, kSolidFs);
    archGlbProgram_ = siteProgram("gate glb", kArchGlbVs, kArchGlbFs);
    holoProgram_ = siteProgram("gate holo", kSolidVs, kHoloFs);
    surfaceProgram_ = makeProgram("gate surface", (version + kSitePlacementGlsl + kSurfaceVs).c_str(),
                                  (version + kSiteLightingGlsl + kPrismaticGlsl + kSurfaceFs).c_str());
    relaySurfaceProgram_ = makeProgram("relay surface", (version + kSitePlacementGlsl + kRelaySurfaceVs).c_str(),
                                       (version + kSiteLightingGlsl + kPrismaticGlsl + kRelaySurfaceFs).c_str());
    relayArcProgram_ = makeProgram("relay arcs", (version + kSitePlacementGlsl + kRelayArcVs).c_str(),
                                   (version + kSiteLightingGlsl + kRelayArcFs).c_str());
    lightProgram_ = makeProgram("gate light", kLightVs, (version + kPrismaticGlsl + kLightFs).c_str());
    noise_ = makeNoiseTexture3D();
    textures_ = makeGateTextures();
    whiteTex_ = makeSolidPixelTex(255, 255, 255);
    flatNormalTex_ = makeSolidPixelTex(128, 128, 255);

    uploadSolidMesh(buildArchGate(), archVao_, archVbo_, archCount_);
    uploadSolidMesh(buildHoloScreenMesh(), holoVao_, holoVbo_, holoCount_);
    uploadSolidMesh(buildRelayGate(), relayVao_, relayVbo_, relayCount_);
    if (!assetsDirectory.empty()) {
        loadGlbAsset(assetsDirectory + "/models/prismatic_arch.glb", "prismatic_arch.glb", archGlb_);
        loadGlbAsset(assetsDirectory + "/models/wormhole_relay.glb", "wormhole_relay.glb", relayGlb_);
    }

    std::vector<float> curtain;
    curtain.reserve(size_t(kCurtainCols) * kCurtainRows * 12);
    for (int i = 0; i < kCurtainCols; ++i)
        for (int j = 0; j < kCurtainRows; ++j) {
            const float x0 = -1.0f + 2.0f * float(i) / kCurtainCols, x1 = -1.0f + 2.0f * float(i + 1) / kCurtainCols;
            const float y0 = float(j) / kCurtainRows, y1 = float(j + 1) / kCurtainRows;
            curtain.insert(curtain.end(), {x0, y0, x1, y0, x1, y1, x0, y0, x1, y1, x0, y1});
        }
    surfaceCount_ = GLsizei(curtain.size() / 2);
    glGenVertexArrays(1, &surfaceVao_);
    glGenBuffers(1, &surfaceVbo_);
    glBindVertexArray(surfaceVao_);
    glBindBuffer(GL_ARRAY_BUFFER, surfaceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(curtain.size() * sizeof(float)), curtain.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

    const std::vector<float> sphere = buildUnitSphere(48, 32);
    relaySurfaceCount_ = GLsizei(sphere.size() / 3);
    glGenVertexArrays(1, &relaySurfaceVao_);
    glGenBuffers(1, &relaySurfaceVbo_);
    glBindVertexArray(relaySurfaceVao_);
    glBindBuffer(GL_ARRAY_BUFFER, relaySurfaceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(sphere.size() * sizeof(float)), sphere.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    const std::vector<RelayArcVertex> arcs = buildRelayArcs();
    relayArcCount_ = GLsizei(arcs.size());
    glGenVertexArrays(1, &relayArcVao_);
    glGenBuffers(1, &relayArcVbo_);
    glBindVertexArray(relayArcVao_);
    glBindBuffer(GL_ARRAY_BUFFER, relayArcVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(arcs.size() * sizeof(RelayArcVertex)), arcs.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(RelayArcVertex), reinterpret_cast<void*>(offsetof(RelayArcVertex, px)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(RelayArcVertex), reinterpret_cast<void*>(offsetof(RelayArcVertex, sx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(RelayArcVertex), reinterpret_cast<void*>(offsetof(RelayArcVertex, u)));

    glGenVertexArrays(1, &emptyVao_);
    glBindVertexArray(0);
    glGenFramebuffers(1, &copyFbo_);
}

GateRenderer::~GateRenderer() {
    auto freeBatches = [](const std::vector<GlbBatch>& batches) {
        for (const GlbBatch& b : batches) {
            glDeleteBuffers(1, &b.vbo);
            glDeleteBuffers(1, &b.ibo);
            glDeleteVertexArrays(1, &b.vao);
        }
    };
    freeBatches(archGlb_);
    freeBatches(relayGlb_);
    for (GLuint t : glbTextures_) glDeleteTextures(1, &t);
    for (GLuint b : {archVbo_, holoVbo_, relayVbo_, surfaceVbo_, relaySurfaceVbo_, relayArcVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {archVao_, holoVao_, relayVao_, surfaceVao_, relaySurfaceVao_, relayArcVao_, emptyVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {solidProgram_, archGlbProgram_, holoProgram_, surfaceProgram_, relaySurfaceProgram_, relayArcProgram_, lightProgram_})
        glDeleteProgram(p);
    for (GLuint t : {noise_, textures_.albedo, textures_.normal, textures_.signs, whiteTex_, flatNormalTex_, copyColor_, copyDepth_})
        glDeleteTextures(1, &t);
    glDeleteFramebuffers(1, &copyFbo_);
}

void GateRenderer::loadGlbAsset(const std::string& path, const char* label, std::vector<GlbBatch>& outBatches) {
    model::GltfFile file;
    std::string error;
    std::vector<std::string> warnings;
    if (!model::readGltf(path, file, error, warnings)) {
        std::fprintf(stderr, "gate: no %s (%s): using procedural fallback\n", path.c_str(), error.c_str());
        return;
    }

    // Decode & upload images on demand (keyed by image index + sRGB flag).
    std::unordered_map<int, GLuint> uploaded;
    auto getTex = [&](int imgIdx, bool srgb, GLuint fallback) -> GLuint {
        if (imgIdx < 0 || size_t(imgIdx) >= file.images.size()) return fallback;
        const int key = imgIdx * 2 + (srgb ? 1 : 0);
        if (auto it = uploaded.find(key); it != uploaded.end()) return it->second;
        Image decoded;
        std::string decErr;
        if (!decodeImage(file.images[size_t(imgIdx)].bytes, file.images[size_t(imgIdx)].mime, decoded, decErr)) {
            std::fprintf(stderr, "gate: image %d decode failed: %s\n", imgIdx, decErr.c_str());
            uploaded[key] = fallback;
            return fallback;
        }
        const GLuint tex = uploadGlbTexture(decoded, srgb);
        glbTextures_.push_back(tex);
        uploaded[key] = tex;
        return tex;
    };

    const size_t texBefore = glbTextures_.size();
    for (const model::GltfNode& node : file.nodes) {
        if (node.mesh < 0 || size_t(node.mesh) >= file.meshes.size()) continue;
        const auto& prims = file.meshes[size_t(node.mesh)];
        for (const model::GltfPrimitive& srcPrim : prims) {
            if (srcPrim.pos.empty() || srcPrim.idx.empty()) continue;
            model::GltfPrimitive prim = srcPrim;
            if (prim.tan.empty() && !prim.nrm.empty() && !prim.uv0.empty()) model::generateTangents(prim);
            const size_t nVerts = prim.vertexCount();
            std::vector<GlbVertex> verts(nVerts);
            for (size_t i = 0; i < nVerts; ++i) {
                float p[3], n[3] = {0, 1, 0}, t[3] = {1, 0, 0};
                model::matPoint(node.world, &prim.pos[i * 3], p);
                if (prim.nrm.size() >= (i + 1) * 3) model::matVector(node.world, &prim.nrm[i * 3], n);
                const float nLen = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (nLen > 1e-6f) { n[0] /= nLen; n[1] /= nLen; n[2] /= nLen; }
                float tw = 1.0f;
                if (prim.tan.size() >= (i + 1) * 4) {
                    model::matVector(node.world, &prim.tan[i * 4], t);
                    const float tLen = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                    if (tLen > 1e-6f) { t[0] /= tLen; t[1] /= tLen; t[2] /= tLen; }
                    tw = prim.tan[i * 4 + 3];
                }
                const float u = prim.uv0.size() >= (i + 1) * 2 ? prim.uv0[i * 2] : 0.0f;
                const float v = prim.uv0.size() >= (i + 1) * 2 ? prim.uv0[i * 2 + 1] : 0.0f;
                float cr = 0.0f, cg = 1.0f, cb = 0.5f, ca = 1.0f;
                if (prim.col.size() >= (i + 1) * 4) {
                    cr = float(prim.col[i * 4 + 0]) / 255.0f;
                    cg = float(prim.col[i * 4 + 1]) / 255.0f;
                    cb = float(prim.col[i * 4 + 2]) / 255.0f;
                    ca = float(prim.col[i * 4 + 3]) / 255.0f;
                }
                verts[i] = {p[0], p[1], p[2], n[0], n[1], n[2], t[0], t[1], t[2], tw, u, v, cr, cg, cb, ca};
            }

            GlbBatch batch;
            batch.indexCount = GLsizei(prim.idx.size());
            batch.baseTex = whiteTex_;
            batch.mrTex = whiteTex_;
            batch.normalTex = flatNormalTex_;
            if (prim.material >= 0 && size_t(prim.material) < file.materials.size()) {
                const model::ModelMaterial& m = file.materials[size_t(prim.material)];
                std::memcpy(batch.baseColor, m.baseColor, sizeof(batch.baseColor));
                batch.metallic = m.metallic;
                batch.roughness = m.roughness;
                batch.normalScale = m.normalScale;
                std::memcpy(batch.emissive, m.emissive, sizeof(batch.emissive));
                batch.emissiveStrength = m.emissiveStrength;
                batch.role = materialRoleFromName(m.name);
                if (m.base.present()) batch.baseTex = getTex(m.base.image, true, whiteTex_);
                if (m.metalRough.present()) batch.mrTex = getTex(m.metalRough.image, false, whiteTex_);
                if (m.normal.present()) batch.normalTex = getTex(m.normal.image, false, flatNormalTex_);
            }

            glGenVertexArrays(1, &batch.vao);
            glGenBuffers(1, &batch.vbo);
            glGenBuffers(1, &batch.ibo);
            glBindVertexArray(batch.vao);
            glBindBuffer(GL_ARRAY_BUFFER, batch.vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(GlbVertex)), verts.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, batch.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(prim.idx.size() * sizeof(uint32_t)), prim.idx.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlbVertex), reinterpret_cast<void*>(offsetof(GlbVertex, px)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GlbVertex), reinterpret_cast<void*>(offsetof(GlbVertex, nx)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GlbVertex), reinterpret_cast<void*>(offsetof(GlbVertex, tx)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(GlbVertex), reinterpret_cast<void*>(offsetof(GlbVertex, u)));
            glEnableVertexAttribArray(4);
            glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(GlbVertex), reinterpret_cast<void*>(offsetof(GlbVertex, cr)));
            outBatches.push_back(batch);
        }
    }
    glBindVertexArray(0);
    if (!outBatches.empty()) {
        std::fprintf(stderr, "gate: loaded %s (%zu batches, %zu textures)\n", label, outBatches.size(), glbTextures_.size() - texBefore);
    }
}

void GateRenderer::drawGlbBatches(const SiteView& view, const std::vector<GlbBatch>& batches) {
    setSiteCommon(archGlbProgram_, view, noise_);
    setInt(archGlbProgram_, "uLocks", view.locks);
    setFloat(archGlbProgram_, "uOpen", view.gateOpen * (1.0 - view.gateClosing));
    setFloat(archGlbProgram_, "uAge", std::min(view.gateAge, 1000.0));
    setFloat(archGlbProgram_, "uDial", view.dial);
    setFloat(archGlbProgram_, "uLockFlash", view.lockFlash);
    setFloat(archGlbProgram_, "uPower", view.power);
    setVec3(archGlbProgram_, "uCameraM", view.cameraM);
    setInt(archGlbProgram_, "uBaseTex", 1);
    setInt(archGlbProgram_, "uMrTex", 2);
    setInt(archGlbProgram_, "uNormalTex", 3);

    const GLint locBaseCol = glGetUniformLocation(archGlbProgram_, "uBaseColor");
    const GLint locEmis = glGetUniformLocation(archGlbProgram_, "uEmissive");
    for (const GlbBatch& b : batches) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, b.baseTex);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, b.mrTex);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, b.normalTex);
        glUniform4fv(locBaseCol, 1, b.baseColor);
        glUniform3fv(locEmis, 1, b.emissive);
        setFloat(archGlbProgram_, "uMetallic", b.metallic);
        setFloat(archGlbProgram_, "uRoughness", b.roughness);
        setFloat(archGlbProgram_, "uNormalScale", b.normalScale);
        setFloat(archGlbProgram_, "uEmissiveStrength", b.emissiveStrength);
        setInt(archGlbProgram_, "uRole", b.role);
        glBindVertexArray(b.vao);
        glDrawElements(GL_TRIANGLES, b.indexCount, GL_UNSIGNED_INT, nullptr);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(0);
}

void GateRenderer::drawHoloConsole(const SiteView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    setSiteCommon(holoProgram_, view, noise_);
    setInt(holoProgram_, "uLocks", view.locks);
    setFloat(holoProgram_, "uOpen", view.gateOpen * (1.0 - view.gateClosing));
    setFloat(holoProgram_, "uDial", view.dial);
    setFloat(holoProgram_, "uDome", view.dome);
    setFloat(holoProgram_, "uPower", view.power);
    setVec3(holoProgram_, "uCameraM", view.cameraM);
    glUniform1iv(glGetUniformLocation(holoProgram_, "uKeys"), kGateLength, view.keys);
    glBindVertexArray(holoVao_);
    glDrawArrays(GL_TRIANGLES, 0, holoCount_);
    glBindVertexArray(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
}

void GateRenderer::draw(const SiteView& view) {
    const bool relay = view.gateStyle == GateStyle::WormholeRelay;
    if (!relay && !archGlb_.empty()) {
        drawGlbBatches(view, archGlb_);
        return;
    }
    if (relay && !relayGlb_.empty()) {
        drawGlbBatches(view, relayGlb_);
        return;
    }
    setSiteCommon(solidProgram_, view, noise_);
    setInt(solidProgram_, "uLocks", view.locks);
    setFloat(solidProgram_, "uOpen", view.gateOpen * (1.0 - view.gateClosing));
    setFloat(solidProgram_, "uAge", std::min(view.gateAge, 1000.0));
    setFloat(solidProgram_, "uDial", view.dial);
    setFloat(solidProgram_, "uLockFlash", view.lockFlash);
    setFloat(solidProgram_, "uDome", view.dome);
    setFloat(solidProgram_, "uPower", view.power);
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
    glBindVertexArray(relay ? relayVao_ : archVao_);
    glDrawArrays(GL_TRIANGLES, 0, relay ? relayCount_ : archCount_);
    glBindVertexArray(0);
}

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
    if (sunShadowState().drawing) return;
    const bool relay = view.gateStyle == GateStyle::WormholeRelay;
    if (view.gateOpen > 0.001) {
        GLint viewport[4];
        glGetIntegerv(GL_VIEWPORT, viewport);
        const int width = viewport[2], height = viewport[3];
        const CameraAxes cam = cameraAxes(view);
        const double age = std::min(view.gateAge, 1000.0);
        const double glow = view.gateOpen * (1.0 - view.gateClosing) * (1.0 + 1.4 * std::exp(-std::pow((age - 0.85) / 0.55, 2.0)));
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

        copyScene(width, height);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glUseProgram(lightProgram_);
        sceneTextures(lightProgram_);
        setVec3(lightProgram_, "uCamFwd", cam.fwd);
        setVec3(lightProgram_, "uLightColor", relay ? dvec3(0.32, 0.72, 1.05) : dvec3(1.24, 0.96, 0.54));
        glUniform2f(glGetUniformLocation(lightProgram_, "uProj"), float(cam.scaleX), float(cam.scaleY));
        setFloat(lightProgram_, "uNearM", cam.nearM);
        setFloat(lightProgram_, "uGlow", glow);
        setFloat(lightProgram_, "uTime", std::fmod(view.time, 3600.0));
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_BLEND);

        copyScene(width, height);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        if (relay) {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            setSiteCommon(relaySurfaceProgram_, view, noise_);
            sceneTextures(relaySurfaceProgram_);
            setVec3(relaySurfaceProgram_, "uSunL", sunL);
            setFloat(relaySurfaceProgram_, "uAge", age);
            setFloat(relaySurfaceProgram_, "uClosing", view.gateClosing);
            glBindVertexArray(relaySurfaceVao_);
            glDrawArrays(GL_TRIANGLES, 0, relaySurfaceCount_);
            glDisable(GL_CULL_FACE);

            // Subtle additive electric energy arcs climbing from the 3 inner pylon coils to the focal orb.
            glBlendFunc(GL_ONE, GL_ONE);
            setSiteCommon(relayArcProgram_, view, noise_);
            setFloat(relayArcProgram_, "uAge", age);
            setFloat(relayArcProgram_, "uClosing", view.gateClosing);
            glBindVertexArray(relayArcVao_);
            glDrawArrays(GL_TRIANGLES, 0, relayArcCount_);
        } else {
            setSiteCommon(surfaceProgram_, view, noise_);
            sceneTextures(surfaceProgram_);
            setVec3(surfaceProgram_, "uSunL", sunL);
            setFloat(surfaceProgram_, "uAge", age);
            setFloat(surfaceProgram_, "uClosing", view.gateClosing);
            setFloat(surfaceProgram_, "uRippleAge", std::min(view.rippleAge, 60.0));
            glUniform2f(glGetUniformLocation(surfaceProgram_, "uRippleAt"), view.rippleAt[0], view.rippleAt[1]);
            glBindVertexArray(surfaceVao_);
            glDrawArrays(GL_TRIANGLES, 0, surfaceCount_);
        }
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        glBindVertexArray(0);
    }

    // Translucent cyan-glass holographic console panel (Prismatic Arch & Ultra-HD Wormhole Relay).
    if (!relay || !relayGlb_.empty()) drawHoloConsole(view);
}

}  // namespace wx
