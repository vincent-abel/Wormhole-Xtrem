#include "render/ship_renderer.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "render/gl_util.h"

namespace wx {

namespace {

// Part of the ship a vertex belongs to; the shader treats each differently.
constexpr float kHullPart = 0.0f, kNozzlePart = 1.0f, kPlumePart = 2.0f, kGearPart = 3.0f, kGlassPart = 4.0f;
constexpr double kNozzleZ = 12.4;

struct ShipVertex {
    float px, py, pz;     // metres, ship frame: x right, y up, nose towards -z
    float nx, ny, nz;
    float r, g, b;
    float part;
};

struct Color {
    float r, g, b;
};
constexpr Color kPearl{0.80f, 0.82f, 0.85f}, kGraphite{0.16f, 0.17f, 0.20f}, kAccent{0.05f, 0.55f, 0.65f}, kGlass{0.03f, 0.06f, 0.10f},
    kMetal{0.35f, 0.36f, 0.40f}, kNozzle{0.55f, 0.75f, 1.0f};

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
    // `belly` flattens the lower half; `offset` moves the whole body.
    void loft(const std::vector<std::array<double, 4>>& sections, Color top, Color bottom, int sides, double belly, const dvec3& offset,
              float part = kHullPart) {
        auto point = [&](const std::array<double, 4>& s, int i) {
            double a = 2.0 * kPi * i / sides;
            double cx = std::cos(a), sy = std::sin(a);
            double k = 1.0 / std::pow(std::pow(std::fabs(cx), 2.4) + std::pow(std::fabs(sy), 2.4), 1.0 / 2.4);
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
    }
    // A wing between a root and a tip chord: {leading edge, trailing edge, thickness}.
    void wing(const dvec3& rootLead, const dvec3& rootTrail, double rootThick, const dvec3& tipLead, const dvec3& tipTrail, double tipThick,
              Color top, Color bottom) {
        const int stations = 10;
        const dvec3 lift = normalize(cross(rootTrail - rootLead, tipLead - rootLead));
        const dvec3 up = lift.y < 0 ? -lift : lift;
        auto profile = [&](const dvec3& lead, const dvec3& trail, double thick, int i, double side) {
            double t = double(i) / stations;
            // Rounded leading edge, sharp trailing edge.
            double h = thick * 2.6 * (std::sqrt(t) * (1.0 - t));
            return lead + (trail - lead) * t + up * (h * side);
        };
        const size_t first = verts.size();
        const dvec3 mid = (rootLead + rootTrail + tipLead + tipTrail) / 4.0;
        for (int i = 0; i < stations; ++i) {
            for (double side : {1.0, -1.0}) {
                dvec3 a = profile(rootLead, rootTrail, rootThick, i, side), b = profile(rootLead, rootTrail, rootThick, i + 1, side);
                dvec3 c = profile(tipLead, tipTrail, tipThick, i + 1, side), d = profile(tipLead, tipTrail, tipThick, i, side);
                quad(a, b, c, d, side > 0 ? top : bottom, mid - up * (0.01 * side));
            }
            // Close the tip.
            quad(profile(tipLead, tipTrail, tipThick, i, 1), profile(tipLead, tipTrail, tipThick, i + 1, 1),
                 profile(tipLead, tipTrail, tipThick, i + 1, -1), profile(tipLead, tipTrail, tipThick, i, -1), kGraphite, mid);
        }
        smooth(first);
    }
    void box(const dvec3& lo, const dvec3& hi, Color color, float part) {
        const dvec3 c = (lo + hi) * 0.5;
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], color, c, part);
    }
    // Replaces the flat normals of the vertices from `first` on by the average over each position.
    void smooth(size_t first) {
        struct Sum { dvec3 n; };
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

// Builds the opaque ship, then the engine plumes; `plumeStart` receives the index of the first plume vertex.
std::vector<ShipVertex> buildShip(size_t& plumeStart) {
    MeshBuilder m;
    // Hull: a long lifting body with a flattened belly.
    m.loft({{-17.0, 0.04, 0.04, -0.15}, {-15.0, 0.42, 0.28, -0.10}, {-12.0, 0.95, 0.60, 0.0}, {-8.0, 1.55, 0.95, 0.10}, {-3.0, 2.05, 1.18, 0.15},
            {3.0, 2.20, 1.20, 0.15}, {8.5, 1.95, 1.05, 0.15}, {12.0, 1.45, 0.82, 0.15}},
           kPearl, kGraphite, 28, 0.55, {0, 0, 0});
    m.quad({-1.45, 0.97, 12.0}, {1.45, 0.97, 12.0}, {1.45, -0.30, 12.0}, {-1.45, -0.30, 12.0}, kGraphite, {0, 0.2, 6.0});
    // Canopy and the dorsal spine behind it.
    m.loft({{-12.4, 0.08, 0.04, 0.52}, {-11.2, 0.55, 0.38, 0.68}, {-8.8, 0.85, 0.62, 0.95}, {-6.2, 0.80, 0.55, 1.12}, {-4.6, 0.30, 0.16, 1.14}},
           kGlass, kGlass, 16, 0.2, {0, 0, 0}, kGlassPart);
    m.loft({{-4.8, 0.35, 0.20, 1.12}, {-1.0, 0.55, 0.34, 1.26}, {6.0, 0.50, 0.30, 1.25}, {11.0, 0.20, 0.10, 1.05}}, kPearl, kPearl, 12, 0.3, {0, 0, 0});
    for (double side : {-1.0, 1.0}) {
        // Swept main wing with an accent tip, and a small canard near the nose.
        m.wing({side * 1.9, 0.05, -4.0}, {side * 2.1, 0.05, 10.5}, 0.42, {side * 11.0, -0.55, 7.2}, {side * 11.2, -0.55, 10.6}, 0.10, kPearl, kGraphite);
        m.wing({side * 11.0, -0.55, 7.2}, {side * 11.2, -0.55, 10.6}, 0.10, {side * 11.9, 0.9, 9.4}, {side * 12.0, 0.9, 11.2}, 0.05, kAccent, kAccent);
        m.wing({side * 1.1, 0.0, -11.5}, {side * 1.2, 0.0, -8.6}, 0.14, {side * 3.6, -0.1, -9.2}, {side * 3.6, -0.1, -8.2}, 0.04, kPearl, kGraphite);
        // Canted tail fin.
        m.wing({side * 1.3, 1.05, 4.5}, {side * 1.4, 1.05, 11.4}, 0.22, {side * 3.2, 4.4, 9.6}, {side * 3.3, 4.4, 12.0}, 0.07, kPearl, kPearl);
        // Engine nacelle, its dark intake and its nozzle.
        const dvec3 at(side * 3.5, -0.20, 0);
        m.loft({{0.5, 0.55, 0.50, 0.0}, {2.0, 1.05, 0.98, 0.0}, {9.5, 1.12, 1.05, 0.0}, {kNozzleZ, 0.92, 0.88, 0.0}}, kMetal, kGraphite, 18, 1.0, at);
        const int seg = 18;
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            auto ring = [&](double a, double r, double z) { return at + dvec3(r * std::cos(a), r * std::sin(a), z); };
            m.tri(ring(0, 0, 0.6), ring(a0, 0.50, 0.55), ring(a1, 0.50, 0.55), kGlass, at + dvec3(0, 0, 3));
            // A dark rim around a bright core.
            m.quad(ring(a0, 0.90, kNozzleZ), ring(a1, 0.90, kNozzleZ), ring(a1, 0.66, kNozzleZ + 0.05), ring(a0, 0.66, kNozzleZ + 0.05), kGraphite,
                   at + dvec3(0, 0, 6));
            m.tri(ring(0, 0, kNozzleZ + 0.06), ring(a0, 0.66, kNozzleZ + 0.05), ring(a1, 0.66, kNozzleZ + 0.05), kNozzle, at + dvec3(0, 0, 6), kNozzlePart);
        }
    }
    // Accent stripes along the hull.
    for (double side : {-1.0, 1.0})
        m.quad({side * 1.62, 0.72, -7.5}, {side * 2.12, 0.86, -2.5}, {side * 2.25, 0.88, 8.0}, {side * 1.95, 0.80, 8.0}, kAccent, {0, 0, 0});
    // Landing gear: a nose strut and two main struts, each on a pad.
    for (const dvec3& foot : {dvec3(0, -1.75, -9.0), dvec3(-2.6, -1.75, 6.5), dvec3(2.6, -1.75, 6.5)}) {
        m.box(foot + dvec3(-0.10, 0.05, -0.10), foot + dvec3(0.10, 1.35, 0.10), kMetal, kGearPart);
        m.box(foot + dvec3(-0.45, -0.05, -0.60), foot + dvec3(0.45, 0.05, 0.60), kGraphite, kGearPart);
    }

    // Engine plumes: thin cones that the shader stretches with the thrust.
    plumeStart = m.verts.size();
    for (double side : {-1.0, 1.0}) {
        const dvec3 at(side * 3.5, -0.20, 0);
        const int seg = 14;
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            dvec3 base0 = at + dvec3(0.62 * std::cos(a0), 0.62 * std::sin(a0), kNozzleZ), base1 = at + dvec3(0.62 * std::cos(a1), 0.62 * std::sin(a1), kNozzleZ);
            m.tri(base0, base1, at + dvec3(0, 0, kNozzleZ + 9.0), kNozzle, at + dvec3(0, 0, kNozzleZ + 3.0), kPlumePart);
        }
    }
    return m.verts;
}

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aPart;
uniform mat4 uViewProj;
uniform mat3 uShip;        // ship frame -> world axes
uniform vec3 uPosition;    // km, relative to the camera
uniform float uPlume, uGear;
out vec3 vNormal; out vec3 vRel; out vec3 vCol; out vec3 vModel; out float vPart;
void main() {
    vec3 p = aPos;
    if (aPart > 1.5 && aPart < 2.5) p.z = 12.4 + (p.z - 12.4) * uPlume;           // plume length follows the thrust
    if (aPart > 2.5 && aPart < 3.5) p.y = mix(0.2, p.y, uGear);                   // gear folds into the belly
    vModel = p;
    vRel = uShip * (p * 0.001) + uPosition;
    vNormal = uShip * aNormal;
    vCol = aCol;
    vPart = aPart;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kFs = R"(#version 450 core
in vec3 vNormal; in vec3 vRel; in vec3 vCol; in vec3 vModel; in float vPart;
uniform vec3 uSunDir, uSunColor, uEngine;
uniform float uGear;
out vec4 oCol;
float gridLine(float v, float spacing) {
    float f = abs(fract(v / spacing - 0.5) - 0.5) * spacing;
    return 1.0 - smoothstep(0.0, 0.035, f);
}
void main() {
    if (vPart > 2.5 && vPart < 3.5 && uGear < 0.02) discard;
    if (vPart > 1.5 && vPart < 2.5) {
        // Plume: hot core fading to nothing at the tip (additive).
        float along = clamp((vModel.z - 12.4) / 9.0, 0.0, 1.0);
        oCol = vec4(uEngine * 0.5 * pow(1.0 - along, 2.2), 1.0);
        return;
    }
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    vec3 albedo = vCol;
    bool glass = vPart > 3.5;
    if (vPart < 0.5) {
        // Hull plating: seams along and across the body.
        float seams = max(gridLine(vModel.z, 2.4), gridLine(vModel.x + vModel.y * 0.6, 1.7));
        albedo *= 1.0 - 0.32 * seams;
    }
    float diffuse = max(dot(n, uSunDir), 0.0);
    // Key light from the sun, a faint fill from the opposite side and a rim so the hull never
    // disappears against black space.
    vec3 col = albedo * (diffuse * uSunColor + 0.09 + 0.08 * max(dot(n, -uSunDir), 0.0));
    vec3 h = normalize(uSunDir + view);
    float fresnel = pow(1.0 - max(dot(n, view), 0.0), 3.0);
    col += uSunColor * pow(max(dot(n, h), 0.0), glass ? 180.0 : 40.0) * (glass ? 2.0 : 0.30);
    col += (glass ? vec3(0.35, 0.50, 0.70) : vec3(0.22, 0.30, 0.42)) * fresnel * (glass ? 0.9 : 0.30);
    if (vPart > 0.5 && vPart < 1.5) col = uEngine;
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
