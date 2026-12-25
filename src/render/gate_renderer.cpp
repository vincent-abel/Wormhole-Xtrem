#include "render/gate_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace wx {

double gateJetLengthM(double /*age*/) { return 0.0; }

namespace {

// Vertex material/part kinds for the solid shader.
constexpr float kSteps = 8, kStone = 9, kAlloy = 10, kKey = 11, kDome = 12, kGlass = 13, kLamp = 14, kVein = 15, kNode = 16, kCodeSlot = 17;
constexpr double kConsoleTilt = 0.36;    // radians: gentle lectern slope of the flat stone/glass console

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
        const dvec3 zero;
        const dvec3* t = uv ? uv : &zero;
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

void buildPlatform(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north) {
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
        b.chamferBox({radial * 6.01 + up * 1.0, tangent, up, radial}, {0.16, 0.022, 0.02}, 0.008, kLamp, 0);
    }
}

void buildPrismaticArch(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north) {
    // Threshold sill bridging the walkable opening (x in [-2.8, 2.8]).
    b.chamferBox({{0, 1.24, 0}, east, up, north}, {2.85, 0.055, 0.78}, 0.02, kStone, 0);
    b.chamferBox({{0, 1.298, 0}, east, up, north}, {2.80, 0.015, 0.14}, 0.006, kVein, 0.05f);
    for (double s : {-1.0, 1.0}) {
        b.chamferBox({{0, 1.295, s * 0.56}, east, up, north}, {2.80, 0.014, 0.045}, 0.005, kAlloy, 0);
    }

    // Two monolithic hexagonal pillars + asymmetric outer monolith buttresses.
    for (double side : {-1.0, 1.0}) {
        const Frame plinth{{side * 3.80, 1.20, 0}, east, north, up};
        // Stepped dark stone base plinth with bronze trim.
        b.chamferBox({{side * 3.80, 1.52, 0}, east, up, north}, {1.06, 0.34, 1.05}, 0.06, kStone, 0);
        b.chamferBox({{side * 3.80, 1.88, 0}, east, up, north}, {1.02, 0.035, 1.01}, 0.012, kAlloy, 0);

        // Main hexagonal monolith pillar shaft (y = 1.88 .. 8.85).
        const std::vector<dvec3> hexPillar = {
            {-0.96, -0.58, 0}, {0.96, -0.58, 0}, {1.00, 0.0, 0}, {0.96, 0.58, 0},
            {-0.96, 0.58, 0},  {-1.00, 0.0, 0},
        };
        extrude(b, plinth, hexPillar, 0.68, 7.65, 0.07, kStone, 0);

        // Inner hexagonal shoulder bevel (y = 7.45 .. 8.75) angling into the lintel.
        const dvec3 shoulderBase(side * 2.85, 7.95, 0);
        const dvec3 shoulderDir = normalize(dvec3(-side * 0.85, 1.0, 0));
        const dvec3 shoulderPerp = normalize(cross(north, shoulderDir));
        b.chamferBox({shoulderBase, shoulderPerp, shoulderDir, north}, {0.58, 0.92, 0.90}, 0.05, kStone, 0);

        // Asymmetric outer monolith buttress: taller on the left (-x), lower stepped fin on the right (+x).
        const double finTop = side < 0 ? 6.95 : 5.15;
        const double finX = side * 4.88;
        b.chamferBox({{finX, 1.20 + (finTop - 1.20) * 0.5, 0}, east, up, north}, {0.42, (finTop - 1.20) * 0.5, 0.68}, 0.06, kStone, 0);
        b.chamferBox({{finX, finTop + 0.04, 0}, east, up, north}, {0.38, 0.04, 0.62}, 0.015, kAlloy, 0);

        // Rising luminous veins along both faces (south & north) and inner jamb of each pillar.
        for (double face : {-1.0, 1.0}) {
            b.chamferBox({{side * 3.55, 5.15, face * 0.62}, east, up, north}, {0.045, 3.35, 0.035}, 0.008, kVein, 0);
            b.chamferBox({{side * 4.05, 4.85, face * 0.62}, east, up, north}, {0.032, 3.05, 0.030}, 0.008, kVein, 0);
            // Diagonal metallic bronze inlay strips flanking the veins.
            b.chamferBox({{side * 3.30, 5.15, face * 0.61}, east, up, north}, {0.025, 3.30, 0.025}, 0.006, kAlloy, 0);
        }
        // Inner jamb luminous vein facing the opening.
        b.chamferBox({{side * 2.79, 4.75, 0}, east, up, north}, {0.035, 3.05, 0.055}, 0.008, kVein, 0);

        // Three harmonic crystal nodes embedded flush on each pillar (nodes 0..2 left, 3..5 right).
        for (int i = 0; i < 3; ++i) {
            const int nodeId = (side < 0 ? i : 3 + i);
            const double ny = 3.15 + i * 1.95;
            for (double face : {-1.0, 1.0}) {
                b.chamferBox({{side * 3.55, ny, face * 0.66}, east, up, north}, {0.13, 0.24, 0.045}, 0.025, kNode, float(nodeId));
                b.chamferBox({{side * 3.55, ny, face * 0.63}, east, up, north}, {0.18, 0.30, 0.025}, 0.01, kAlloy, 0);
            }
        }
    }

    // Hexagonal monolithic crown / lintel spanning the top (y = 8.45 .. 10.15) with subtle asymmetry.
    b.chamferBox({{0, 9.08, 0}, east, up, north}, {4.82, 0.68, 0.94}, 0.08, kStone, 0);
    // Asymmetric faceted crown cap peaking slightly off-center at x = -0.35.
    const Frame crownFrame{{-0.30, 9.55, 0}, east, north, up};
    extrude(b, crownFrame, {{-4.15, -0.78, 0}, {3.85, -0.78, 0}, {4.25, 0.0, 0}, {3.85, 0.78, 0}, {-4.15, 0.78, 0}, {-4.55, 0.0, 0}}, 0.0, 0.62, 0.14, kStone, 0,
            0.35);
    // Taller left monolith spire accent for unmistakable asymmetric silhouette.
    b.chamferBox({{-3.85, 9.95, 0}, east, up, north}, {0.58, 0.62, 0.64}, 0.07, kStone, 0);
    b.chamferBox({{-3.85, 10.56, 0}, east, up, north}, {0.52, 0.04, 0.58}, 0.015, kAlloy, 0);

    // Crown veins converging toward the apex keystone crystal (node 6).
    for (double face : {-1.0, 1.0}) {
        b.chamferBox({{0, 8.95, face * 0.95}, east, up, north}, {3.45, 0.045, 0.035}, 0.008, kVein, 0);
        b.chamferBox({{0, 9.38, face * 0.94}, east, up, north}, {2.65, 0.032, 0.028}, 0.008, kAlloy, 0);
        // Apex keystone crystal (node 6).
        b.chamferBox({{0, 8.95, face * 0.99}, east, up, north}, {0.26, 0.34, 0.065}, 0.045, kNode, 6.0f);
        b.chamferBox({{0, 8.95, face * 0.95}, east, up, north}, {0.34, 0.42, 0.035}, 0.015, kAlloy, 0);
    }
    // Underside lintel vein above the opening.
    b.chamferBox({{0, 8.40, 0}, east, up, north}, {2.85, 0.035, 0.065}, 0.008, kVein, 0);
}

void buildConsole(Builder& b, const dvec3& east, const dvec3& up, const dvec3& north) {
    const double z = -kConsoleDistanceM;
    // Monolithic dark stone lectern plinth.
    b.chamferBox({{0, 0.44, z}, east, up, north}, {0.56, 0.50, 0.38}, 0.06, kStone, 0);
    b.chamferBox({{0, 0.08, z}, east, up, north}, {0.64, 0.14, 0.46}, 0.04, kStone, 0);
    b.chamferBox({{0, 0.94, z}, east, up, north}, {0.58, 0.025, 0.40}, 0.01, kAlloy, 0);

    // Flat tilted stone & dark-glass console desk.
    const dvec3 slope(0, std::sin(kConsoleTilt), std::cos(kConsoleTilt));
    const dvec3 normal(0, std::cos(kConsoleTilt), -std::sin(kConsoleTilt));
    const dvec3 head(0, 1.04, z);
    const Frame desk{head, east, slope, normal};

    b.chamferBox(desk, {0.52, 0.34, 0.045}, 0.018, kAlloy, 0);
    b.chamferBox({head + normal * 0.044, east, slope, normal}, {0.48, 0.30, 0.012}, 0.004, kGlass, 0);

    // 7 illuminated code-display slots along the top of the glass console (grouped 3 - 3 - 1).
    const double slotX[7] = {-0.34, -0.25, -0.16, -0.03, 0.06, 0.15, 0.28};
    for (int i = 0; i < kGateLength; ++i) {
        b.chamferBox({head + east * slotX[i] + slope * 0.21 + normal * 0.058, east, slope, normal}, {0.036, 0.042, 0.008}, 0.003, kCodeSlot, float(i));
    }
    // Two thin bronze separator ticks between 3-3-1.
    for (double sepX : {-0.095, 0.215}) {
        b.chamferBox({head + east * sepX + slope * 0.21 + normal * 0.058, east, slope, normal}, {0.012, 0.005, 0.006}, 0.002, kAlloy, 0);
    }

    // 36 alphanumeric touch-keys in a clean 9 x 4 grid on the flat console surface.
    for (int symbol = 0; symbol < kGateSymbols; ++symbol) {
        const int col = symbol % 9, row = symbol / 9;
        const double kx = (col - 4.0) * 0.095;
        const double ky = 0.09 - row * 0.068;
        b.chamferBox({head + east * kx + slope * ky + normal * 0.058, east, slope, normal}, {0.038, 0.025, 0.008}, 0.003, kKey, float(symbol), true);
    }

    // Sleek amber activation crystal bar at the front edge of the console.
    b.chamferBox({head - slope * 0.22 + normal * 0.060, east, slope, normal}, {0.22, 0.022, 0.014}, 0.006, kDome, 0);
}

std::vector<GateVertex> buildGate() {
    Builder b;
    const dvec3 east(1, 0, 0), up(0, 1, 0), north(0, 0, 1);
    buildPlatform(b, east, up, north);
    buildPrismaticArch(b, east, up, north);
    buildConsole(b, east, up, north);
    return b.verts;
}

// ---------------------------------------------------------------------------------------------
// Solid shader: dark carved stone, brushed bronze/gold inlays, rising luminous veins, and
// flat stone/glass console.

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
            if (uKeys[i] == symbol) p -= vec3(0.0, 0.9359, -0.3523) * 0.006;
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
    s.n = normalize(n + bump * 1.3);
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
    if (dot(n, view) < 0.0 && (kind == 8 || kind == 9)) n = -n;
    float patches = rich(vRest * 0.13) * 0.6 + rich(vRest * 0.41 + 0.3) * 0.4;
    float streaks = rich(vec3(vRest.x * 2.3, vRest.y * 0.12, vRest.z * 2.3 + 0.7));
    float pixel = length(fwidth(vRest)) + 1e-4;

    // Height along the monolith pillars (0 at platform, 1 at crown).
    float hNorm = clamp((vRest.y - 1.25) / 7.9, 0.0, 1.0);
    // Rising luminous vein progress: climbs with locks during dialling, surges to 1 on open.
    float dialReach = float(uLocks) / 7.0;
    float openSurge = uOpen > 0.001 ? clamp(uAge / 0.75, 0.0, 1.0) : 0.0;
    float veinReach = max(dialReach, openSurge);
    float veinActive = 1.0 - smoothstep(veinReach - 0.06, veinReach + 0.02, hNorm);

    Surface s;
    vec3 glow = vec3(0.0);
    if (kind == 8 || kind == 9) {
        triplanar(vRest, n, 1.0, 2.3, s);
        float away = length(vRest.xz);
        if (kind == 8) {
            s.albedo *= (0.48 + 0.38 * patches);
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
                float band = smoothstep(0.02, 0.0, abs(away - 5.25) - 0.22);
                s.albedo = mix(s.albedo, vec3(0.06, 0.06, 0.07), band * 0.85);
                s.rough = mix(s.rough, 0.30, band);
                float inlay = line(away - 5.25, 0.032);
                s.albedo = mix(s.albedo, vec3(0.58, 0.44, 0.22), inlay);
                s.metal = mix(s.metal, 1.0, inlay);
                s.rough = mix(s.rough, 0.26, inlay);
            }
        } else {
            // Dark carved basalt/slate monolith stone with subtle carved mineral veins.
            s.albedo *= vec3(0.24, 0.23, 0.26) * (0.72 + 0.50 * patches) * (0.82 + 0.25 * streaks);
            s.rough = clamp(s.rough * 0.92, 0.45, 0.92);
            // Fine procedural mineral gold flecks along carved cracks.
            float crack = 1.0 - smoothstep(0.0, 0.025, abs(rich(vRest * 1.4 + vec3(0.0, 0.3, 0.0)) - 0.5));
            s.albedo = mix(s.albedo, vec3(0.45, 0.33, 0.16), crack * 0.35);
            s.metal = mix(s.metal, 0.6, crack * 0.35);
            glow += vec3(1.8, 1.05, 0.25) * crack * veinActive * (0.18 + 0.65 * uOpen + 0.35 * uDial) * uPower;
        }
    } else if (kind == 10) {
        // Brushed bronze / warm gold metallic inlays.
        triplanar(vRest, n, 0.0, 0.8, s);
        s.albedo = mix(s.albedo, vec3(0.68, 0.51, 0.24), 0.72) * (0.78 + 0.40 * patches);
        s.metal = 0.92;
        s.rough = clamp(s.rough * 0.55 + 0.12, 0.16, 0.55);
    } else if (kind == 15) {
        // Rising luminous veins embedded in the pillars and lintel.
        triplanar(vRest, n, 0.0, 0.6, s);
        s.albedo = vec3(0.55, 0.38, 0.15);
        s.metal = 0.85;
        s.rough = 0.22;
        float pulse = 0.82 + 0.18 * sin(uTime * 4.5 - hNorm * 10.0);
        float intensity = veinActive * (0.35 * uDial + 1.85 * uOpen + 1.2 * uLockFlash) + 0.05 * uPower;
        glow += vec3(2.8, 1.65, 0.42) * intensity * pulse;
    } else if (kind == 16) {
        // Harmonic crystal nodes (6 on pillars + 1 apex keystone).
        int nodeId = int(vAux + 0.5);
        bool on = nodeId < uLocks || uOpen > 0.05;
        float flash = (nodeId == uLocks - 1 || (nodeId == 6 && uLocks > 0)) ? uLockFlash : 0.0;
        s.albedo = vec3(0.22, 0.12, 0.03);
        s.metal = 0.1; s.rough = 0.08; s.ao = 1.0; s.n = n;
        float core = pow(max(dot(n, view), 0.0), 1.4);
        glow += (on ? vec3(3.4, 1.85, 0.40) * (0.65 + 0.65 * core) * (0.9 + 0.1 * sin(uTime * 5.0 + float(nodeId)))
                    : vec3(0.14, 0.06, 0.015) * core) + vec3(4.5, 2.8, 1.1) * flash;
    } else if (kind == 14) {
        // Warm amber step riser lamps.
        s.albedo = vec3(0.05); s.metal = 0.0; s.rough = 0.2; s.ao = 1.0; s.n = n;
        float run = fract(atan(vRest.x, vRest.z) / 6.2831853 * 3.0 - uTime * 0.45);
        glow += vec3(1.6, 1.05, 0.45) * 0.14 * (0.4 + 0.6 * uNight) * (1.0 - uOpen)
              + vec3(2.6, 1.55, 0.40) * (uDial * pow(run, 6.0) * 1.8 + uOpen * 1.25);
    } else if (kind == 13) {
        // Dark polished stone/glass console surface.
        triplanar(vRest, n, 1.0, 0.8, s);
        s.albedo = vec3(0.035, 0.038, 0.045);
        s.metal = 0.15;
        s.rough = 0.14;
    } else if (kind == 17) {
        // The 7 illuminated code slots on the flat console.
        int slot = int(vAux + 0.5);
        bool filled = uKeys[slot] >= 0 || slot < uLocks;
        s.albedo = vec3(0.04, 0.05, 0.06);
        s.metal = 0.1; s.rough = 0.12; s.ao = 1.0; s.n = n;
        glow += filled ? vec3(2.4, 1.45, 0.38) * 1.1 : vec3(0.10, 0.08, 0.05);
    } else if (kind == 11) {
        // Alphanumeric touch-keys on the flat console.
        triplanar(vRest, n, 0.0, 0.7, s);
        s.albedo = vec3(0.14, 0.13, 0.12);
        s.metal = 0.75;
        s.rough = 0.28;
        int symbol = int(vAux + 0.5);
        bool pressed = false;
        for (int i = 0; i < 7; ++i) pressed = pressed || uKeys[i] == symbol;
        glow += pressed ? vec3(2.8, 1.55, 0.35) * 0.9 : vec3(0.35, 0.24, 0.10) * (0.25 + 0.35 * uNight);
    } else if (kind == 12) {
        // Amber activation crystal bar on the console.
        s.albedo = vec3(0.30, 0.12, 0.02);
        s.metal = 0.0; s.rough = 0.08; s.ao = 1.0; s.n = n;
        float core = pow(max(dot(n, view), 0.0), 1.8);
        float pulse = 0.75 + 0.25 * sin(uTime * (2.0 + 5.0 * uDial));
        glow += vec3(2.8, 1.35, 0.28) * (0.08 + uDome * pulse) * (0.25 + 0.75 * core);
    } else {
        triplanar(vRest, n, 0.0, 1.0, s);
    }

    if (kind != 8) s.albedo *= mix(0.68, 1.0, uPower);
    vec3 col = shade(s, view) + glow * uPower;
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// ---------------------------------------------------------------------------------------------
// Open arch: vertical golden/amber prismatic light curtain parting smoothly from the center.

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
float prismaticThreads(vec2 p, float t) {
    float a = sin(p.x * 11.0 + smoothNoise(vec3(p * 1.4, t * 0.4)) * 3.5);
    float b = sin(p.x * 23.0 - p.y * 2.5 + t * 1.8);
    float c = smoothNoise(vec3(p.x * 3.2, p.y * 1.2 - t * 0.7, t * 0.25));
    return pow(0.5 + 0.5 * a, 3.0) * 0.55 + pow(0.5 + 0.5 * b, 4.0) * 0.35 + c * 0.45;
}
)";

const char* kSurfaceVs = R"(
layout(location=0) in vec2 aGrid;
uniform float uTime, uRippleAge;
uniform vec2 uRippleAt;
out vec3 vRel; out vec3 vPos; out vec3 vN; out vec2 vLocal;
void main() {
    // aGrid.x in [-1, 1] across opening, aGrid.y in [0, 1] from sill (1.28) to crown (8.85).
    float x = aGrid.x * 2.82;
    float y = mix(1.28, 8.85, aGrid.y);
    float ripple = 0.0;
    if (uRippleAge < 4.0) {
        float d = length(vec2(x, y - 5.25) - uRippleAt) - uRippleAge * 2.6;
        ripple = 0.04 * exp(-uRippleAge * 1.4) * sin(d * 8.0) * exp(-d * d * 1.1);
    }
    float z = 0.015 * sin(x * 2.4 + uTime * 1.5) * sin(aGrid.y * 3.14159) + ripple;
    vPos = vec3(x, y, z);
    vN = normalize(vec3(-0.04 * cos(x * 2.4 + uTime * 1.5), 0.0, -1.0));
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
void main() {
    // Clip cleanly to the hexagonal inner arch opening (beveled top corners above y = 7.45).
    float absX = abs(vPos.x);
    float maxHalfW = vPos.y > 7.45 ? mix(2.82, 1.68, clamp((vPos.y - 7.45) / 1.40, 0.0, 1.0)) : 2.82;
    if (absX > maxHalfW) discard;

    // Vertical golden/amber prismatic light curtain parting smoothly from the center.
    float partT = clamp((uAge - 0.50) / 2.10, 0.0, 1.0);
    float smoothPart = partT * partT * (3.0 - 2.0 * partT);
    float closeShrink = 1.0 - clamp(uClosing, 0.0, 1.0);
    float curtainHalf = mix(0.03, 1.02, smoothPart) * closeShrink;
    float normX = absX / max(maxHalfW, 0.01);
    if (normX > curtainHalf) discard;

    // Bright luminous parting edge where the vertical slit widens.
    float edgeDist = curtainHalf - normX;
    float partingEdge = exp(-edgeDist * edgeDist * 180.0) * (1.0 - 0.6 * smoothPart * closeShrink);

    vec3 view = normalize(uCameraM - vPos);
    vec3 n = normalize(vN);
    if (dot(n, view) < 0.0) n = -n;
    float facing = max(dot(n, view), 0.0);
    float fresnel = 0.04 + 0.96 * pow(1.0 - facing, 4.0);

    vec2 uv = gl_FragCoord.xy / uViewport;
    float threads = prismaticThreads(vPos.xy * 0.65, uTime);
    vec2 bend = vec2(dot(n, uCamRight), dot(n, uCamUp)) * 0.035 + vec2((threads - 0.5) * 0.006, 0.0);
    vec2 bent = clamp(uv + bend, vec2(0.001), vec2(0.999));
    if (texture(uSceneDepth, bent).r > gl_FragCoord.z) bent = uv;
    vec3 behind = texture(uScene, bent).rgb;

    // Prismatic golden/amber spectrum & vertical interference bands.
    float prismShift = sin(vPos.x * 4.5 + uTime * 0.9 + threads * 2.0);
    vec3 amberDeep = vec3(0.75, 0.34, 0.04);
    vec3 goldBright = vec3(1.55, 1.05, 0.28);
    vec3 ivoryPrism = vec3(1.85, 1.45, 0.78);
    vec3 spectrum = mix(amberDeep, goldBright, 0.5 + 0.5 * prismShift);
    spectrum = mix(spectrum, ivoryPrism, clamp(threads * 0.55, 0.0, 0.75));

    // Vertical shimmer bands and subtle warm border along the stone jambs.
    float centerGlow = exp(-normX * normX * 4.5) * 0.35;
    float jambGlow = smoothstep(0.82, 1.0, normX) * 0.75;
    vec3 light = spectrum * (0.65 + 0.70 * threads + centerGlow + jambGlow);
    light += vec3(2.8, 2.0, 0.95) * partingEdge * 1.45;
    light += vec3(1.4, 0.95, 0.35) * pow(1.0 - facing, 2.5) * 0.65;

    float through = 0.22 * (1.0 - fresnel);
    vec3 col = behind * through * vec3(1.0, 0.88, 0.62) + light * (1.0 - through * 0.7);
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
uniform vec3 uCameraM, uCamRight, uCamUp, uCamFwd;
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
    vec3 source = vec3(clamp(pos.x, -2.2, 2.2), clamp(pos.y, 1.6, 8.2), 0.0);
    vec3 to = source - pos;
    float d2 = dot(to, to);
    vec3 n = normalize(cross(dFdx(pos), dFdy(pos)));
    if (dot(n, uCameraM - pos) < 0.0) n = -n;
    float facing = clamp(dot(n, normalize(to)) * 0.75 + 0.25, 0.0, 1.0);
    float power = uGlow * 48.0 / (d2 + 10.0) * (1.0 - smoothstep(50.0, 95.0, sqrt(d2)));
    float shimmer = 0.7 + 0.4 * prismaticThreads(pos.xz * 0.45, uTime);
    vec3 scene = texture(uScene, uv).rgb;
    float luma = dot(scene, vec3(0.3, 0.5, 0.2));
    vec3 albedo = clamp(scene / (luma + 0.06) * 0.26, 0.03, 0.7);
    oCol = vec4(albedo * vec3(1.0, 0.66, 0.22) * power * facing * shimmer, 1.0);
})";

constexpr int kCurtainCols = 64, kCurtainRows = 64;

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
                                  (version + kSiteLightingGlsl + kPrismaticGlsl + kSurfaceFs).c_str());
    lightProgram_ = makeProgram("gate light", kLightVs, (version + kPrismaticGlsl + kLightFs).c_str());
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
    glGenVertexArrays(1, &emptyVao_);
    glBindVertexArray(0);
    glGenFramebuffers(1, &copyFbo_);
}

GateRenderer::~GateRenderer() {
    for (GLuint b : {solidVbo_, surfaceVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {solidVao_, surfaceVao_, emptyVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {solidProgram_, surfaceProgram_, lightProgram_}) glDeleteProgram(p);
    for (GLuint t : {noise_, textures_.albedo, textures_.normal, textures_.signs, copyColor_, copyDepth_}) glDeleteTextures(1, &t);
    glDeleteFramebuffers(1, &copyFbo_);
}

void GateRenderer::draw(const SiteView& view) {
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
    glBindVertexArray(solidVao_);
    glDrawArrays(GL_TRIANGLES, 0, solidCount_);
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
    if (view.gateOpen <= 0.001 || sunShadowState().drawing) return;
    GLint viewport[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    const int width = viewport[2], height = viewport[3];
    const CameraAxes cam = cameraAxes(view);
    const double age = std::min(view.gateAge, 1000.0);
    const double glow = view.gateOpen * (1.0 - view.gateClosing) * (1.0 + 1.8 * std::exp(-std::pow((age - 0.85) / 0.55, 2.0)));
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
    glDepthMask(GL_TRUE);
    setSiteCommon(surfaceProgram_, view, noise_);
    sceneTextures(surfaceProgram_);
    setVec3(surfaceProgram_, "uSunL", sunL);
    setFloat(surfaceProgram_, "uAge", age);
    setFloat(surfaceProgram_, "uClosing", view.gateClosing);
    setFloat(surfaceProgram_, "uRippleAge", std::min(view.rippleAge, 60.0));
    glUniform2f(glGetUniformLocation(surfaceProgram_, "uRippleAt"), view.rippleAt[0], view.rippleAt[1]);
    glBindVertexArray(surfaceVao_);
    glDrawArrays(GL_TRIANGLES, 0, surfaceCount_);
    glBindVertexArray(0);
}

}  // namespace wx
