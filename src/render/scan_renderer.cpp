#include "render/scan_renderer.h"

#include <cmath>

#include "render/gl_util.h"

namespace wx {

namespace {

const char* kScanVs = R"(#version 450 core
layout(location = 0) in vec3 aDir;
layout(location = 1) in vec4 aColor;
uniform mat4 uViewProj;
out vec4 vColor;
void main() {
    vColor = aColor;
    gl_Position = uViewProj * vec4(aDir, 1.0);
}
)";

const char* kScanFs = R"(#version 450 core
in vec4 vColor;
out vec4 oCol;
void main() { oCol = vColor; }
)";

constexpr int kSegments = 96;

}  // namespace

ScanRenderer::ScanRenderer() {
    program_ = makeProgram("scan spheres", kScanVs, kScanFs);
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 7 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 7 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
    glBindVertexArray(0);
}

ScanRenderer::~ScanRenderer() {
    glDeleteBuffers(1, &vbo_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
}

void ScanRenderer::draw(const ScanView& view) {
    if (view.spheres.empty()) return;
    vertices_.clear();
    // One point of a circle, as its direction from the camera; a point behind the camera's plane is
    // still sent, and the card clips the segment that crosses it.
    auto point = [&](const dvec3& rel, const float c[4]) {
        const dvec3 d = rel / std::max(length(rel), 1e-30);
        vertices_.insert(vertices_.end(), {float(d.x), float(d.y), float(d.z), c[0], c[1], c[2], c[3]});
    };
    auto circle = [&](const dvec3& centre, const dvec3& u, const dvec3& v, double radius, const float c[4]) {
        dvec3 prev = centre + u * radius;
        for (int i = 1; i <= kSegments; ++i) {
            const double a = 2.0 * kPi * i / kSegments;
            const dvec3 next = centre + (u * std::cos(a) + v * std::sin(a)) * radius;
            point(prev, c);
            point(next, c);
            prev = next;
        }
    };
    for (const ScanSphere& s : view.spheres) {
        if (!(s.radiusKm > 0)) continue;
        const double dist = length(s.centreKm);
        // The outline as seen from here: the circle where the lines of sight touch the sphere.
        if (dist > s.radiusKm * 1.0001) {
            const dvec3 axis = s.centreKm / dist;
            const dvec3 u = normalize(cross(axis, std::fabs(axis.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0)));
            const dvec3 v = cross(axis, u);
            const double r = s.radiusKm * std::sqrt(1.0 - (s.radiusKm / dist) * (s.radiusKm / dist));
            circle(s.centreKm - axis * (s.radiusKm * s.radiusKm / dist), u, v, r, s.rgba);
        }
        if (s.limbOnly && dist > s.radiusKm) continue;
        // Its three great circles, fainter.
        const float faint[4] = {s.rgba[0], s.rgba[1], s.rgba[2], s.rgba[3] * 0.45f};
        circle(s.centreKm, dvec3(1, 0, 0), dvec3(0, 0, 1), s.radiusKm, faint);
        circle(s.centreKm, dvec3(1, 0, 0), dvec3(0, 1, 0), s.radiusKm, faint);
        circle(s.centreKm, dvec3(0, 1, 0), dvec3(0, 0, 1), s.radiusKm, faint);
    }
    if (vertices_.empty()) return;

    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    const size_t bytes = vertices_.size() * sizeof(float);
    if (bytes > capacity_) {
        capacity_ = bytes * 2;
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(capacity_), nullptr, GL_STREAM_DRAW);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, GLsizeiptr(bytes), vertices_.data());
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    glUseProgram(program_);
    setMat4(program_, "uViewProj", view.viewProj);
    glBindVertexArray(vao_);
    glDrawArrays(GL_LINES, 0, GLsizei(vertices_.size() / 7));
    glBindVertexArray(0);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_BLEND);
}

}  // namespace wx
