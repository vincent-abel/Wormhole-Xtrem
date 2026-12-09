#include "render/ship_renderer.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "render/gl_util.h"

namespace wx {

namespace {

// Part of the ship a vertex belongs to; the shader treats each differently.
constexpr float kHullPart = 0.0f, kNozzlePart = 1.0f, kPlumePart = 2.0f, kGearPart = 3.0f, kGlassPart = 4.0f, kDishPart = 5.0f,
                kRampPart = 6.0f, kLightPart = 7.0f, kMetalPart = 8.0f, kBridgePart = 9.0f;
constexpr double kNozzleZ = 12.4;
constexpr double kDishX = 0.0, kDishZ = -1.45;   // the vertical axis the sensor dish turns about

struct ShipVertex {
    float px, py, pz;     // metres, ship frame: x right, y up, bow towards -z
    float nx, ny, nz;
    float r, g, b;
    float part;
};

struct Color {
    float r, g, b;
};
constexpr Color kPearl{0.78f, 0.79f, 0.80f}, kGraphite{0.15f, 0.16f, 0.18f}, kAccent{0.86f, 0.40f, 0.07f}, kGlass{0.03f, 0.06f, 0.10f},
    kMetal{0.30f, 0.31f, 0.34f}, kDarkMetal{0.11f, 0.11f, 0.12f}, kNozzle{0.55f, 0.75f, 1.0f}, kTank{0.52f, 0.54f, 0.57f},
    kRed{1.0f, 0.08f, 0.05f}, kGreen{0.05f, 1.0f, 0.20f}, kWhite{1.0f, 1.0f, 1.0f};

class MeshBuilder {
public:
    // A flat triangle whose normal points away from `inside`.
    void tri(dvec3 a, dvec3 b, dvec3 c, Color color, const dvec3& inside, float part = kHullPart) {
        dvec3 n = normalize(cross(b - a, c - a));
        if (dot(n, (a + b + c) / 3.0 - inside) < 0) n = -n;
        for (const dvec3& p : {a, b, c})
            verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), color.r, color.g, color.b, part});
    }
    void quad(dvec3 a, dvec3 b, dvec3 c, dvec3 d, Color color, const dvec3& inside, float part = kHullPart) {
        tri(a, b, c, color, inside, part);
        tri(a, c, d, color, inside, part);
    }
    // A smooth body stretched along z through sections {z, half width, half height, y of the axis}.
    // `belly` flattens the lower half, `squareness` goes from 2 (an ellipse) towards a box, `offset`
    // moves the whole body, and `caps` closes the two ends.
    void loft(const std::vector<std::array<double, 4>>& sections, Color top, Color bottom, int sides, double belly, const dvec3& offset,
              float part = kHullPart, double squareness = 2.4, bool caps = false, Color capColor = kGraphite) {
        auto point = [&](const std::array<double, 4>& s, int i) {
            double a = 2.0 * kPi * i / sides;
            double cx = std::cos(a), sy = std::sin(a);
            double k = 1.0 / std::pow(std::pow(std::fabs(cx), squareness) + std::pow(std::fabs(sy), squareness), 1.0 / squareness);
            double y = s[2] * sy * k;
            if (y < 0) y *= belly;
            return dvec3(s[1] * cx * k, s[3] + y, s[0]) + offset;
        };
        const size_t first = verts.size();
        for (size_t s = 0; s + 1 < sections.size(); ++s) {
            dvec3 axis = dvec3(0, 0.5 * (sections[s][3] + sections[s + 1][3]), 0.5 * (sections[s][0] + sections[s + 1][0])) + offset;
            for (int i = 0; i < sides; ++i) {
                dvec3 a = point(sections[s], i), b = point(sections[s], i + 1), c = point(sections[s + 1], i + 1), d = point(sections[s + 1], i);
                bool upper = std::sin(2.0 * kPi * (i + 0.5) / sides) > -0.15;
                quad(a, b, c, d, upper ? top : bottom, axis, part);
            }
        }
        smooth(first);
        if (!caps) return;
        for (const auto* s : {&sections.front(), &sections.back()}) {
            const dvec3 centre = dvec3(0, (*s)[3], (*s)[0]) + offset;
            const dvec3 inside = dvec3(0, (*s)[3], 0.5 * (sections.front()[0] + sections.back()[0])) + offset;
            for (int i = 0; i < sides; ++i) tri(centre, point(*s, i), point(*s, i + 1), capColor, inside, part);
        }
    }
    void box(const dvec3& lo, const dvec3& hi, Color color, float part) {
        const dvec3 c = (lo + hi) * 0.5;
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], color, c, part);
    }
    // A disc facing along z, for the bright bottom of an engine bell.
    void disc(const dvec3& centre, double radius, Color color, const dvec3& inside, float part, int seg = 24) {
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            tri(centre, centre + dvec3(radius * std::cos(a0), radius * std::sin(a0), 0), centre + dvec3(radius * std::cos(a1), radius * std::sin(a1), 0),
                color, inside, part);
        }
    }
    // Replaces the flat normals of the vertices from `first` on by the average over each position.
    void smooth(size_t first) {
        std::vector<std::pair<std::array<int, 3>, dvec3>> sums;
        auto key = [](const ShipVertex& v) { return std::array<int, 3>{int(std::lround(v.px * 500)), int(std::lround(v.py * 500)), int(std::lround(v.pz * 500))}; };
        for (size_t i = first; i < verts.size(); ++i) {
            auto k = key(verts[i]);
            dvec3 n(verts[i].nx, verts[i].ny, verts[i].nz);
            bool found = false;
            for (auto& [sk, sn] : sums)
                if (sk == k) { sn += n; found = true; break; }
            if (!found) sums.emplace_back(k, n);
        }
        for (size_t i = first; i < verts.size(); ++i) {
            auto k = key(verts[i]);
            for (const auto& [sk, sn] : sums)
                if (sk == k) {
                    dvec3 n = normalize(sn);
                    verts[i].nx = float(n.x); verts[i].ny = float(n.y); verts[i].nz = float(n.z);
                    break;
                }
        }
    }
    std::vector<ShipVertex> verts;
};

// The three engines: {x, y, radius of the bell's mouth}.
constexpr double kEngines[3][3] = {{0.0, 0.10, 1.45}, {-4.7, 0.30, 1.35}, {4.7, 0.30, 1.35}};

// Builds the opaque ship, then the engine plumes; `plumeStart` receives the index of the first plume vertex.
//
// A survey corvette, built like a spacecraft and not like an aeroplane: a broad, slab-sided hull with
// a blunt bow, a bridge with a band of windows, two fuel tanks on its back, a turning sensor dish,
// three large engine bells (one on the hull, two on outboard nacelles) and four landing legs. Nothing
// on it is a wing.
std::vector<ShipVertex> buildShip(size_t& plumeStart) {
    MeshBuilder m;
    // Hull.
    m.loft({{-13.5, 0.9, 0.12, -0.15}, {-13.1, 1.5, 0.40, -0.12}, {-12.0, 2.1, 0.80, -0.05}, {-9.5, 2.7, 1.15, 0.05}, {-5.0, 3.05, 1.45, 0.10},
            {1.0, 3.10, 1.55, 0.10}, {6.0, 2.95, 1.50, 0.10}, {8.6, 2.5, 1.30, 0.10}, {9.6, 2.0, 1.05, 0.10}},
           kPearl, kGraphite, 32, 0.70, {0, 0, 0}, kHullPart, 3.6, true);
    // Bridge: the shader cuts a band of windows round it.
    m.loft({{-10.7, 0.5, 0.15, 1.00}, {-9.9, 1.3, 0.55, 1.25}, {-7.5, 1.6, 0.85, 1.55}, {-4.5, 1.5, 0.80, 1.70}, {-3.2, 0.9, 0.40, 1.70},
            {-2.8, 0.3, 0.10, 1.65}},
           kPearl, kPearl, 24, 0.3, {0, 0, 0}, kBridgePart, 3.0, true, kPearl);
    // Two fuel tanks on the back, each held by two straps.
    for (double side : {-1.0, 1.0}) {
        const dvec3 at(side * 1.5, 1.72, 0);
        m.loft({{0.3, 0.15, 0.15, 0}, {0.6, 0.55, 0.55, 0}, {1.1, 0.72, 0.72, 0}, {7.0, 0.72, 0.72, 0}, {7.5, 0.55, 0.55, 0}, {7.8, 0.15, 0.15, 0}},
               kTank, kTank, 18, 1.0, at, kMetalPart, 2.0, true, kTank);
        for (double z : {2.0, 6.0}) m.box({side * 1.5 - 0.80, 1.2, z - 0.18}, {side * 1.5 + 0.80, 2.50, z + 0.18}, kAccent, kMetalPart);
    }
    // Sensor mast and its dish, a shallow cone tipped back that the shader turns about the mast.
    m.box({kDishX - 0.14, 1.5, kDishZ - 0.14}, {kDishX + 0.14, 3.15, kDishZ + 0.14}, kMetal, kMetalPart);
    {
        const dvec3 hub(kDishX, 3.25, kDishZ);
        const dvec3 axis = normalize(dvec3(0, 0.55, -1.0)), u(1, 0, 0), v = normalize(cross(axis, u));
        const int seg = 20;
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            auto rim = [&](double a) { return hub + axis * 0.42 + (u * std::cos(a) + v * std::sin(a)) * 1.15; };
            m.tri(hub, rim(a0), rim(a1), kPearl, hub - axis, kDishPart);
        }
        // Three struts hold the receiver in front of the dish.
        const dvec3 feed = hub + axis * 1.05;
        for (int k = 0; k < 3; ++k) {
            double a = 2 * kPi * k / 3;
            auto rim = [&](double b) { return hub + axis * 0.42 + (u * std::cos(b) + v * std::sin(b)) * 1.15; };
            m.tri(rim(a - 0.05), rim(a + 0.05), feed, kMetal, hub, kDishPart);
        }
    }
    // Two whip aerials on the bow.
    for (double side : {-1.0, 1.0}) m.box({side * 1.2 - 0.03, 0.8, -11.03}, {side * 1.2 + 0.03, 2.9, -10.97}, kMetal, kMetalPart);

    // Engines. The middle one closes the hull; the two others sit in nacelles held by thick pylons.
    m.loft({{9.3, 1.05, 1.05, 0}, {10.5, 1.05, 1.05, 0}, {11.4, 1.20, 1.20, 0}, {kNozzleZ, 1.45, 1.45, 0}}, kDarkMetal, kDarkMetal, 24, 1.0,
           {0, kEngines[0][1], 0}, kMetalPart, 2.0);
    for (double side : {-1.0, 1.0}) {
        const dvec3 at(side * 4.7, 0.30, 0);
        m.loft({{1.0, 0.45, 0.45, 0}, {1.7, 0.98, 0.98, 0}, {3.2, 1.30, 1.30, 0}, {9.6, 1.30, 1.30, 0}, {10.6, 1.08, 1.08, 0}},
               kPearl, kGraphite, 24, 1.0, at, kHullPart, 2.0, true, kGlass);
        m.loft({{10.5, 1.02, 1.02, 0}, {11.3, 1.12, 1.12, 0}, {kNozzleZ, 1.35, 1.35, 0}}, kDarkMetal, kDarkMetal, 24, 1.0, at, kMetalPart, 2.0);
        m.box({side * 2.6, -0.25, 3.6}, {side * 3.75, 0.85, 9.0}, kPearl, kHullPart);
        // Position lights on the outside of each nacelle: red to port, green to starboard.
        m.box({side * 6.0 - 0.18, 0.15, 5.8}, {side * 6.0 + 0.18, 0.50, 6.2}, side < 0 ? kRed : kGreen, kLightPart);
    }
    for (const auto& e : kEngines) {
        const dvec3 at(e[0], e[1], 0);
        m.disc(at + dvec3(0, 0, kNozzleZ - 0.9), e[2] * 0.80, kNozzle, at + dvec3(0, 0, 6), kNozzlePart);
    }
    // White strobes on the back and under the bow.
    m.box({-0.18, 1.62, 8.6}, {0.18, 1.95, 9.0}, kWhite, kLightPart);
    m.box({-0.18, -0.98, -6.2}, {0.18, -0.74, -5.8}, kWhite, kLightPart);

    // Landing gear: two legs under the bow and one under each nacelle, each with a brace and a pad.
    for (const dvec3& foot : {dvec3(-1.7, -1.75, -8.5), dvec3(1.7, -1.75, -8.5), dvec3(-4.7, -1.75, 7.0), dvec3(4.7, -1.75, 7.0)}) {
        m.box(foot + dvec3(-0.13, 0.05, -0.13), foot + dvec3(0.13, 1.30, 0.13), kMetal, kGearPart);
        m.box(foot + dvec3(-0.07, 0.50, -0.95), foot + dvec3(0.07, 0.62, 0.0), kMetal, kGearPart);
        m.box(foot + dvec3(-0.55, -0.02, -0.75), foot + dvec3(0.55, 0.10, 0.75), kDarkMetal, kGearPart);
    }
    // Boarding ramp under the hull, hinged at its front edge.
    m.box({-0.95, -1.07, 2.2}, {0.95, -0.99, 5.4}, kMetal, kRampPart);
    m.box({-0.95, -0.99, 2.2}, {-0.85, -0.90, 5.4}, kAccent, kRampPart);
    m.box({0.85, -0.99, 2.2}, {0.95, -0.90, 5.4}, kAccent, kRampPart);

    // Engine plumes: thin cones that the shader stretches with the thrust.
    plumeStart = m.verts.size();
    for (const auto& e : kEngines) {
        const dvec3 at(e[0], e[1], 0);
        const int seg = 16;
        const double r = e[2] * 0.78;
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            dvec3 base0 = at + dvec3(r * std::cos(a0), r * std::sin(a0), kNozzleZ), base1 = at + dvec3(r * std::cos(a1), r * std::sin(a1), kNozzleZ);
            m.tri(base0, base1, at + dvec3(0, 0, kNozzleZ + 11.0), kNozzle, at + dvec3(0, 0, kNozzleZ + 3.0), kPlumePart);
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
out vec3 vNormal; out vec3 vRel; out vec3 vCol; out vec3 vModel; out vec3 vModelN; out float vPart;
void main() {
    vec3 p = aPos, n = aNormal;
    if (aPart > 1.5 && aPart < 2.5) p.z = 12.4 + (p.z - 12.4) * uPlume;           // plume length follows the thrust
    if (aPart > 2.5 && aPart < 3.5) p.y = mix(0.2, p.y, uGear);                   // gear folds into the belly
    if (aPart > 4.5 && aPart < 5.5) {                                             // the dish turns about its mast
        float c = cos(uSpin), s = sin(uSpin);
        vec2 d = p.xz - vec2(0.0, -1.45);
        p.xz = vec2(0.0, -1.45) + vec2(d.x * c + d.y * s, -d.x * s + d.y * c);
        n.xz = vec2(n.x * c + n.z * s, -n.x * s + n.z * c);
    }
    if (aPart > 5.5 && aPart < 6.5) {                                             // the ramp swings down to the ground
        float a = uRamp * 0.235, c = cos(a), s = sin(a);
        vec2 d = vec2(p.z - 2.2, p.y + 1.03);
        p.z = 2.2 + d.x * c + d.y * s;
        p.y = -1.03 - d.x * s + d.y * c;
    }
    vModel = p;
    vModelN = n;
    vRel = uShip * (p * 0.001) + uPosition;
    vNormal = uShip * n;
    vCol = aCol;
    vPart = aPart;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kFs = R"(#version 450 core
in vec3 vNormal; in vec3 vRel; in vec3 vCol; in vec3 vModel; in vec3 vModelN; in float vPart;
uniform vec3 uSunDir, uSunColor, uEngine, uVelDir;
uniform float uGear, uTime, uHeat, uThrust;
out vec4 oCol;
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
// 1 inside a line of the given half width (metres) around d = 0, with a soft edge one pixel wide.
float line(float d, float halfWidth) {
    float w = fwidth(d) + 1e-4;
    return 1.0 - smoothstep(halfWidth, halfWidth + w, abs(d));
}
// Distance to the nearest edge of a grid cell, in metres, and the cell's id.
float cellEdge(vec2 uv, vec2 size, out vec2 id) {
    vec2 g = uv / size;
    g.x += 0.5 * mod(floor(g.y), 2.0);          // every other row is shifted, like brickwork
    id = floor(g);
    vec2 f = fract(g);
    return min(min(f.x, 1.0 - f.x) * size.x, min(f.y, 1.0 - f.y) * size.y);
}
void main() {
    if (vPart > 2.5 && vPart < 3.5 && uGear < 0.02) discard;
    if (vPart > 1.5 && vPart < 2.5) {
        // Plume: a hot core fading to nothing at the tip, with standing shock diamonds and a flicker (additive).
        float along = clamp((vModel.z - 12.4) / 11.0, 0.0, 1.0);
        float diamonds = 0.75 + 0.35 * sin(along * 38.0 - uTime * 9.0) * (1.0 - along);
        float flicker = 0.9 + 0.1 * sin(uTime * 47.0 + vModel.x * 3.0) * sin(uTime * 31.0);
        oCol = vec4(uEngine * 0.5 * pow(1.0 - along, 2.2) * diamonds * flicker, 1.0);
        return;
    }
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    vec3 albedo = vCol;
    vec3 glow = vec3(0.0);
    bool glass = vPart > 3.5 && vPart < 4.5;
    bool hull = vPart < 0.5 || vPart > 8.5;
    float shine = 0.30, gloss = 40.0;

    // Plating is laid along the hull: pick the two model axes that lie in the surface.
    vec3 an = abs(vModelN);
    vec2 uv = an.y > max(an.x, an.z) ? vModel.zx : (an.x > an.z ? vModel.zy : vModel.xy);
    if (hull) {
        vec2 id, id2;
        float edge = cellEdge(uv, vec2(2.6, 1.25), id);
        float tone = hash21(id);
        bool belly = vModelN.y < -0.35;
        if (belly) {
            // Heat shield: small dark tiles.
            float tile = cellEdge(uv, vec2(0.55, 0.55), id2);
            albedo = vec3(0.075, 0.078, 0.085) * (0.8 + 0.5 * hash21(id2 + 7.0));
            albedo *= 1.0 - 0.6 * line(tile, 0.018);
            shine = 0.12;
        } else {
            albedo *= 0.88 + 0.17 * tone;
            if (tone > 0.90) albedo *= 0.80;                                 // a plate that was replaced
            if (tone < 0.14) albedo = mix(albedo, vec3(0.42, 0.44, 0.47), 0.7);   // bare metal access hatch
            // Small plates inside some of the big ones, and a row of fasteners along every seam.
            float sub = cellEdge(uv + 13.0, vec2(0.65, 0.42), id2);
            if (hash21(id * 1.7 + 3.0) > 0.55) albedo *= 1.0 - 0.16 * line(sub, 0.012);
            albedo *= 1.0 - 0.45 * line(edge, 0.022);
            vec2 rivet = fract(uv / 0.26) - 0.5;
            albedo *= 1.0 - 0.35 * (1.0 - smoothstep(0.10, 0.16, length(rivet))) * step(edge, 0.16) * step(0.06, edge);
            // Orange band along the flanks, broken by the hull number's blocks.
            float band = line(vModel.y + 0.05, 0.16) * step(0.55, an.x) * step(-11.5, vModel.z) * step(vModel.z, 8.5) * step(abs(vModel.x), 3.6);
            float blocks = step(0.5, fract(vModel.z * 0.9)) * step(-10.5, vModel.z) * step(vModel.z, -8.0);
            albedo = mix(albedo, vec3(0.86, 0.40, 0.07) * (0.85 + 0.2 * tone), band * (1.0 - blocks));
            // Chevron on the back, between the tanks.
            float chevron = line(abs(vModel.x) * 0.9 - (vModel.z + 6.5) * 0.5, 0.14) * step(0.7, vModelN.y) * step(abs(vModel.x), 2.2) * step(vModel.z, -1.5);
            albedo = mix(albedo, vec3(0.86, 0.40, 0.07), chevron * step(vPart, 0.5));
            // Portholes along the flanks, most of them lit.
            if (an.x > 0.75 && abs(vModel.x) < 3.4 && vModel.z > -9.0 && vModel.z < 7.0) {
                float cell = floor(vModel.z / 1.3);
                vec2 d = vec2((fract(vModel.z / 1.3) - 0.5) * 1.3, vModel.y - 0.72);
                float port = 1.0 - smoothstep(0.17, 0.21, length(d));
                float on = step(0.30, hash21(vec2(cell, 3.0)));
                albedo = mix(albedo, vec3(0.02, 0.03, 0.05), port);
                glow += vec3(1.0, 0.82, 0.55) * port * on * 0.9;
            }
            // Radiator grilles on the outside of the nacelles, glowing dull red when the engines work.
            if (abs(vModel.x) > 5.55 && vModel.z > 4.2 && vModel.z < 9.2 && abs(vModel.y - 0.30) < 0.75) {
                float slat = step(0.5, fract(vModel.y / 0.16));
                albedo = mix(vec3(0.06), vec3(0.16), slat);
                glow += vec3(1.0, 0.22, 0.05) * (1.0 - slat) * (0.10 + 0.9 * uThrust) * (0.8 + 0.2 * sin(uTime * 2.0 + vModel.z));
            }
        }
        // Grime: streaks running aft, soot near the engines.
        float grime = vnoise(uv * vec2(0.35, 5.0)) * 0.6 + vnoise(uv * vec2(1.7, 9.0)) * 0.4;
        albedo *= 0.80 + 0.28 * grime;
        albedo *= 1.0 - 0.35 * smoothstep(7.5, 10.5, vModel.z) * (0.5 + 0.5 * vnoise(uv * 1.3));
    }
    if (vPart > 8.5) {
        // Bridge windows: a band of glass panes with frames between them.
        float pane = atan(vModel.x, -(vModel.z + 4.2)) * 6.0;
        float h = (vModel.y - (2.02 + 0.03 * (vModel.z + 7.5))) / 0.26;
        if (abs(h) < 1.0 && vModel.z < -4.6 && abs(fract(pane) - 0.5) < 0.43) {
            glass = true;
            albedo = vec3(0.03, 0.06, 0.10);
            glow += vec3(0.30, 0.55, 0.70) * 0.22 * (0.6 + 0.4 * hash21(vec2(floor(pane), 1.0)));
        }
    }
    if (vPart > 7.5 && vPart < 8.5) {
        // Bare metal: brushed along the axis, with rings on the engine bells and the tanks.
        albedo *= 0.82 + 0.30 * vnoise(vec2(vModel.z * 14.0, atan(vModel.y, vModel.x) * 2.0));
        albedo *= 1.0 - 0.30 * line(fract(vModel.z / 0.75) - 0.5, 0.03);
        shine = 0.55; gloss = 24.0;
    }
    if (vPart > 2.5 && vPart < 3.5) { shine = 0.5; gloss = 20.0; }

    float diffuse = max(dot(n, uSunDir), 0.0);
    // Key light from the sun, a faint fill from the opposite side and a rim so the hull never
    // disappears against black space.
    vec3 col = albedo * (diffuse * uSunColor + 0.09 + 0.08 * max(dot(n, -uSunDir), 0.0));
    vec3 h = normalize(uSunDir + view);
    float fresnel = pow(1.0 - max(dot(n, view), 0.0), 3.0);
    col += uSunColor * pow(max(dot(n, h), 0.0), glass ? 180.0 : gloss) * (glass ? 2.0 : shine);
    col += (glass ? vec3(0.35, 0.50, 0.70) : vec3(0.22, 0.30, 0.42)) * fresnel * (glass ? 0.9 : 0.30);
    col += glow;
    // The engines light the stern.
    col += albedo * uEngine * 0.10 * smoothstep(6.0, 12.4, vModel.z) * max(vModelN.z, 0.0);
    // Air friction: the faces that meet the air glow orange, then white.
    float facing = max(dot(n, uVelDir), 0.0);
    float heat = uHeat * (0.25 + 0.75 * facing * facing) * (0.75 + 0.25 * vnoise(uv * 3.0 + uTime * 6.0));
    col += vec3(2.6, 0.9, 0.25) * heat + vec3(1.5, 1.4, 1.2) * max(heat - 0.6, 0.0);
    if (vPart > 0.5 && vPart < 1.5) {
        // The bottom of an engine bell: a bright core, flickering.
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
    program_ = makeProgram("ship", kVs, kFs);
    size_t plumeStart = 0;
    std::vector<ShipVertex> verts = buildShip(plumeStart);
    vertexCount_ = GLsizei(verts.size());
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
    const double t = 0.25 + 0.75 * view.thrust;
    if (view.hyperspace) glUniform3f(glGetUniformLocation(program_, "uEngine"), 3.0f, 3.5f, 5.0f);
    else glUniform3f(glGetUniformLocation(program_, "uEngine"), float(0.5 * t), float(1.1 * t), float(2.6 * t));
    setFloat(program_, "uPlume", view.hyperspace ? 1.6 : view.thrust);
    setFloat(program_, "uGear", view.gear);
    setFloat(program_, "uRamp", view.ramp);
    setFloat(program_, "uTime", std::fmod(view.time, 3600.0));
    setFloat(program_, "uSpin", std::fmod(view.time * 0.9, 2.0 * kPi));
    setFloat(program_, "uHeat", view.heat);
    setFloat(program_, "uThrust", view.hyperspace ? 1.0 : view.thrust);
    setVec3(program_, "uVelDir", view.velDir);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, plumeStart_);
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
