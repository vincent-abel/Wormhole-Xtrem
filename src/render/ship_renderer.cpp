#include "render/ship_renderer.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "render/gl_util.h"

namespace wx {

namespace {

struct ShipVertex {
    float px, py, pz;     // metres, ship frame: x right, y up, nose towards -z
    float nx, ny, nz;
    float r, g, b;
    float glow;           // 1 on the engine nozzles
};

struct Color {
    float r, g, b;
};
constexpr Color kHull{0.72f, 0.74f, 0.78f}, kHullDark{0.30f, 0.32f, 0.36f}, kAccent{0.95f, 0.45f, 0.10f}, kGlass{0.05f, 0.09f, 0.16f},
    kNozzle{0.55f, 0.75f, 1.0f};

class MeshBuilder {
public:
    // A flat triangle whose normal points away from `inside`.
    void tri(dvec3 a, dvec3 b, dvec3 c, Color color, const dvec3& inside, float glow = 0.0f) {
        dvec3 n = normalize(cross(b - a, c - a));
        if (dot(n, (a + b + c) / 3.0 - inside) < 0) n = -n;
        for (const dvec3& p : {a, b, c})
            verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), color.r, color.g, color.b, glow});
    }
    void quad(dvec3 a, dvec3 b, dvec3 c, dvec3 d, Color color, const dvec3& inside, float glow = 0.0f) {
        tri(a, b, c, color, inside, glow);
        tri(a, c, d, color, inside, glow);
    }
    // A body stretched along z through elliptical sections {z, half width, half height, y of the axis}.
    void loft(const std::vector<std::array<double, 4>>& sections, Color top, Color bottom, int sides = 12) {
        auto point = [&](const std::array<double, 4>& s, int i) {
            double a = 2.0 * kPi * i / sides;
            // A slightly squared-off ellipse reads better than a round tube.
            double cx = std::cos(a), sy = std::sin(a);
            double k = 1.0 / std::pow(std::pow(std::fabs(cx), 2.6) + std::pow(std::fabs(sy), 2.6), 1.0 / 2.6);
            return dvec3(s[1] * cx * k, s[3] + s[2] * sy * k, s[0]);
        };
        for (size_t s = 0; s + 1 < sections.size(); ++s) {
            dvec3 axis(0, 0.5 * (sections[s][3] + sections[s + 1][3]), 0.5 * (sections[s][0] + sections[s + 1][0]));
            for (int i = 0; i < sides; ++i) {
                dvec3 a = point(sections[s], i), b = point(sections[s], i + 1), c = point(sections[s + 1], i + 1), d = point(sections[s + 1], i);
                bool upper = std::sin(2.0 * kPi * (i + 0.5) / sides) > -0.2;
                quad(a, b, c, d, upper ? top : bottom, axis);
            }
        }
    }
    // A thin slab between four corners (for wings and fins).
    void slab(dvec3 a, dvec3 b, dvec3 c, dvec3 d, double thickness, Color top, Color bottom) {
        dvec3 n = normalize(cross(b - a, d - a)) * (thickness * 0.5);
        dvec3 mid = (a + b + c + d) / 4.0;
        quad(a + n, b + n, c + n, d + n, top, mid);
        quad(a - n, b - n, c - n, d - n, bottom, mid);
        const dvec3 ring[4] = {a, b, c, d};
        for (int i = 0; i < 4; ++i) {
            const dvec3& p = ring[i];
            const dvec3& q = ring[(i + 1) % 4];
            quad(p + n, q + n, q - n, p - n, kHullDark, mid);
        }
    }
    std::vector<ShipVertex> verts;
};

std::vector<ShipVertex> buildShip() {
    MeshBuilder m;
    // Fuselage, nose to tail.
    m.loft({{-13.0, 0.05, 0.05, 0.0}, {-11.0, 0.55, 0.40, 0.0}, {-7.0, 1.25, 0.85, 0.10}, {-2.0, 1.75, 1.15, 0.20}, {4.0, 1.90, 1.20, 0.20},
            {8.5, 1.60, 1.00, 0.20}, {10.0, 1.20, 0.75, 0.20}},
           kHull, kHullDark);
    m.quad({-1.2, 0.95, 10.0}, {1.2, 0.95, 10.0}, {1.2, -0.55, 10.0}, {-1.2, -0.55, 10.0}, kHullDark, {0, 0.2, 5.0});
    // Canopy.
    m.loft({{-8.6, 0.10, 0.05, 0.85}, {-7.4, 0.60, 0.42, 1.00}, {-5.2, 0.80, 0.62, 1.22}, {-2.6, 0.70, 0.50, 1.30}, {-1.2, 0.20, 0.10, 1.25}}, kGlass, kGlass, 10);
    for (double side : {-1.0, 1.0}) {
        // Delta wing with an orange leading stripe.
        m.slab({side * 1.5, 0.05, -3.0}, {side * 9.0, -0.35, 6.8}, {side * 9.4, -0.35, 9.2}, {side * 1.7, 0.05, 8.6}, 0.26, kHull, kHullDark);
        m.slab({side * 1.55, 0.21, -2.6}, {side * 8.9, -0.19, 6.9}, {side * 9.0, -0.19, 7.5}, {side * 1.6, 0.21, -1.2}, 0.04, kAccent, kAccent);
        // Winglet.
        m.slab({side * 9.0, -0.35, 7.0}, {side * 9.5, 1.4, 8.6}, {side * 9.6, 1.4, 9.6}, {side * 9.4, -0.35, 9.2}, 0.14, kAccent, kHullDark);
        // Canted tail fin.
        m.slab({side * 1.0, 1.1, 5.0}, {side * 2.3, 3.9, 8.6}, {side * 2.4, 3.9, 10.2}, {side * 1.1, 1.1, 9.6}, 0.18, kHull, kHull);
        // Engine nacelle and its nozzle.
        MeshBuilder nacelle;
        nacelle.loft({{1.5, 0.35, 0.35, 0.0}, {3.0, 0.85, 0.80, 0.0}, {9.0, 0.90, 0.85, 0.0}, {11.0, 0.70, 0.65, 0.0}}, kHull, kHullDark, 10);
        for (ShipVertex v : nacelle.verts) {
            v.px += float(side * 2.9);
            v.py += -0.15f;
            m.verts.push_back(v);
        }
        const dvec3 c(side * 2.9, -0.15, 11.0);
        const int seg = 12;
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            m.tri(c, c + dvec3(0.62 * std::cos(a0), 0.58 * std::sin(a0), 0), c + dvec3(0.62 * std::cos(a1), 0.58 * std::sin(a1), 0), kNozzle,
                  c - dvec3(0, 0, 1), 1.0f);
        }
    }
    return m.verts;
}

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aGlow;
uniform mat4 uViewProj;
uniform mat3 uShip;        // ship frame -> world axes
uniform vec3 uPosition;    // km, relative to the camera
out vec3 vNormal; out vec3 vRel; out vec3 vCol; out float vGlow;
void main() {
    vRel = uShip * (aPos * 0.001) + uPosition;
    vNormal = uShip * aNormal;
    vCol = aCol;
    vGlow = aGlow;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kFs = R"(#version 450 core
in vec3 vNormal; in vec3 vRel; in vec3 vCol; in float vGlow;
uniform vec3 uSunDir, uSunColor, uEngine;
out vec4 oCol;
void main() {
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    float diffuse = max(dot(n, uSunDir), 0.0);
    // Key light from the sun, a faint fill from the opposite side and a rim so the hull never
    // disappears against black space.
    vec3 col = vCol * (diffuse * uSunColor + 0.10 + 0.10 * max(dot(n, -uSunDir), 0.0));
    vec3 h = normalize(uSunDir + view);
    float gloss = vCol.b > vCol.r * 1.5 ? 1.2 : 0.25;
    col += uSunColor * pow(max(dot(n, h), 0.0), 50.0) * gloss;
    col += vec3(0.25, 0.35, 0.50) * pow(1.0 - max(dot(n, view), 0.0), 3.0) * 0.35;
    col = mix(col, uEngine, vGlow);
    col = 1.0 - exp(-col * 1.15);
    oCol = vec4(pow(col, vec3(1.0 / 2.2)), 1.0);
})";

}  // namespace

ShipRenderer::ShipRenderer() {
    program_ = makeProgram("ship", kVs, kFs);
    std::vector<ShipVertex> verts = buildShip();
    vertexCount_ = GLsizei(verts.size());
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
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(ShipVertex), reinterpret_cast<void*>(offsetof(ShipVertex, glow)));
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
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, vertexCount_);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
