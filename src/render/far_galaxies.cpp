#include "render/far_galaxies.h"

#include <cmath>
#include <cstddef>

#include "render/gl_util.h"

namespace wx {

namespace {

constexpr int kViewCells = 3;              // galaxies are shown up to this many universe cells away
constexpr size_t kCloudSprites = 5000;
// A galaxy larger than this on screen gets a finer cloud with sparkles along its arms.
constexpr size_t kDetailSprites = 60000;
constexpr double kDetailPixels = 40.0;
constexpr double kPickPixels = 12.0;

const char* kCloudVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in float aRadius; layout(location=2) in float aBright; layout(location=3) in vec4 aCol;
uniform mat4 uViewProj;
uniform mat3 uRot;          // that galaxy's frame -> the current frame
uniform vec3 uOffset;       // its centre relative to the camera
uniform float uPixelsPerUnit, uGain;
out vec4 vCol;
void main() {
    vec3 w = uRot * aPos + uOffset;
    float d = max(length(w), 1.0);
    float size = 2.0 * aRadius * uPixelsPerUnit / d;
    // A sprite smaller than a pixel keeps its total light.
    float energy = size < 1.0 ? size * size : 1.0;
    vCol = vec4(aCol.rgb * aBright * uGain * energy, 1.0);
    gl_Position = uViewProj * vec4(w, 1.0);
    gl_PointSize = clamp(size, 1.0, 1024.0);
})";
const char* kCloudFs = R"(#version 450 core
in vec4 vCol;
out vec4 oCol;
void main() {
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard;
    oCol = vec4(vCol.rgb * exp(-r2 * 3.5) * (1.0 - r2), 1.0);
})";
const char* kDotVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uPos;
void main() {
    gl_Position = uViewProj * vec4(uPos, 1.0);
    gl_PointSize = 3.0;
})";
const char* kDotFs = R"(#version 450 core
uniform vec3 uColor;
out vec4 oCol;
void main() {
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard;
    oCol = vec4(uColor * (1.0 - r2), 1.0);
})";

void setMat3(GLint location, const Quat& q) {
    dvec3 cx = q.rotate({1, 0, 0}), cy = q.rotate({0, 1, 0}), cz = q.rotate({0, 0, 1});
    float m[9] = {float(cx.x), float(cx.y), float(cx.z), float(cy.x), float(cy.y), float(cy.z), float(cz.x), float(cz.y), float(cz.z)};
    glUniformMatrix3fv(location, 1, GL_FALSE, m);
}

}  // namespace

FarGalaxies::FarGalaxies(const Universe& universe, JobSystem& jobs) : universe_(universe), jobs_(jobs) {
    cloudProgram_ = makeProgram("far galaxies", kCloudVs, kCloudFs);
    dotProgram_ = makeProgram("far galaxy dot", kDotVs, kDotFs);
    cloudRotLoc_ = glGetUniformLocation(cloudProgram_, "uRot");
    cloudOffsetLoc_ = glGetUniformLocation(cloudProgram_, "uOffset");
    dotPosLoc_ = glGetUniformLocation(dotProgram_, "uPos");
    dotColorLoc_ = glGetUniformLocation(dotProgram_, "uColor");
    glGenVertexArrays(1, &emptyVao_);
}

FarGalaxies::~FarGalaxies() {
    for (auto& [cell, g] : galaxies_) {
        glDeleteBuffers(1, &g.vbo);
        glDeleteVertexArrays(1, &g.vao);
    }
    glDeleteVertexArrays(1, &emptyVao_);
    glDeleteProgram(cloudProgram_);
    glDeleteProgram(dotProgram_);
}

dvec3 FarGalaxies::centerInFrame(const GalaxyDesc& frame, const GalaxyDesc& other, const dvec3& ship) {
    return frame.rot.conjugate().rotate(Universe::separation(frame, other)) - ship;
}

bool FarGalaxies::idle() const {
    if (!pending_.empty()) return false;
    for (const auto& [cell, g] : galaxies_)
        if (g.detailRequested && !g.detailed) return false;
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->done.empty();
}

void FarGalaxies::upload(Impostor& g, const std::vector<GlowVertex>& verts) {
    if (!g.vao) {
        glGenVertexArrays(1, &g.vao);
        glGenBuffers(1, &g.vbo);
    }
    g.count = GLsizei(verts.size());
    glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(GlowVertex)), verts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GlowVertex), reinterpret_cast<void*>(offsetof(GlowVertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(GlowVertex), reinterpret_cast<void*>(offsetof(GlowVertex, radius)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(GlowVertex), reinterpret_cast<void*>(offsetof(GlowVertex, brightness)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(GlowVertex), reinterpret_cast<void*>(offsetof(GlowVertex, r)));
    glBindVertexArray(0);
}

void FarGalaxies::request(const GalaxyCell& cell, const GalaxyParams& params, bool detailed) {
    jobs_.submit([shared = shared_, cell, params, detailed] {
        Galaxy galaxy(params);
        std::vector<GlowVertex> verts;
        for (const GlowSprite& g : galaxy.glowCloud(detailed ? kDetailSprites : kCloudSprites, detailed))
            verts.push_back({g.x, g.y, g.z, g.radius, g.brightness, g.r, g.g, g.b, 255});
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->done.push_back({cell, detailed, std::move(verts)});
    });
}

void FarGalaxies::update(const GalaxyDesc& frame, const dvec3& ship) {
    std::vector<Shared::Result> done;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        done.swap(shared_->done);
    }
    for (auto& r : done) {
        if (r.detailed) {
            auto it = galaxies_.find(r.cell);
            if (it == galaxies_.end()) continue;   // dropped while its finer cloud was being built
            upload(it->second, r.vertices);
            it->second.detailed = true;
            continue;
        }
        auto it = pending_.find(r.cell);
        if (it == pending_.end()) continue;
        Impostor g;
        g.desc = it->second;
        pending_.erase(it);
        upload(g, r.vertices);
        galaxies_.emplace(r.cell, g);
    }

    const GalaxyCell here = Universe::cellOfPoint(frame, ship);
    auto tooFar = [&](const GalaxyCell& c) {
        return std::llabs(c.x - here.x) > kViewCells + 1 || std::llabs(c.y - here.y) > kViewCells + 1 || std::llabs(c.z - here.z) > kViewCells + 1;
    };
    for (auto it = galaxies_.begin(); it != galaxies_.end();) {
        if (tooFar(it->first)) {
            glDeleteBuffers(1, &it->second.vbo);
            glDeleteVertexArrays(1, &it->second.vao);
            it = galaxies_.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(empty_, tooFar);
    std::erase_if(pending_, [&](const auto& item) { return tooFar(item.first); });

    for (int64_t x = -kViewCells; x <= kViewCells; ++x)
        for (int64_t y = -kViewCells; y <= kViewCells; ++y)
            for (int64_t z = -kViewCells; z <= kViewCells; ++z) {
                GalaxyCell cell{here.x + x, here.y + y, here.z + z};
                if (galaxies_.count(cell) || pending_.count(cell) || empty_.count(cell)) continue;
                auto desc = universe_.galaxyAt(cell);
                if (!desc) {
                    empty_.insert(cell);
                    continue;
                }
                pending_.emplace(cell, *desc);
                request(cell, desc->params, false);
            }
}

void FarGalaxies::draw(const GalaxyDesc& frame, const dvec3& ship, const Mat4& viewProj, double pixelsPerRadian, double gain) {
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_PROGRAM_POINT_SIZE);
    const Quat toFrame = frame.rot.conjugate();
    // The light adds up, so the order does not matter: first every cloud, then every point, each
    // program set up once.
    struct Dot {
        dvec3 center;
        double point;
        bool warm;
    };
    std::vector<Dot> dots;
    glUseProgram(cloudProgram_);
    setMat4(cloudProgram_, "uViewProj", viewProj);
    setFloat(cloudProgram_, "uPixelsPerUnit", pixelsPerRadian);
    setFloat(cloudProgram_, "uGain", 0.009 * gain);
    for (auto& [cell, g] : galaxies_) {
        if (cell == frame.cell) continue;
        const dvec3 center = centerInFrame(frame, g.desc, ship);
        const double pixels = g.desc.params.radius / length(center) * pixelsPerRadian;
        if (pixels > kDetailPixels && !g.detailRequested) {
            g.detailRequested = true;
            request(cell, g.desc.params, true);
        }
        if (pixels > 1.5 && g.count > 0) {
            setMat3(cloudRotLoc_, (toFrame * g.desc.rot).normalized());
            glUniform3f(cloudOffsetLoc_, float(center.x), float(center.y), float(center.z));
            glBindVertexArray(g.vao);
            glDrawArrays(GL_POINTS, 0, g.count);
        }
        // A point keeps the galaxy on the sky when it is too small to show a shape.
        const double point = (1.0 - smoothstep(4.0, 12.0, pixels)) * std::min(1.2, 0.02 * pixels * pixels + 0.25);
        if (point > 0.01) dots.push_back({center, point, g.desc.params.diskDensity <= 0 || g.desc.params.type == GalaxyType::Lenticular});
    }
    if (!dots.empty()) {
        glUseProgram(dotProgram_);
        setMat4(dotProgram_, "uViewProj", viewProj);
        glBindVertexArray(emptyVao_);
        for (const Dot& d : dots) {
            glUniform3f(dotPosLoc_, float(d.center.x), float(d.center.y), float(d.center.z));
            glUniform3f(dotColorLoc_, float(d.point) * (d.warm ? 1.0f : 0.8f), float(d.point) * 0.85f, float(d.point) * (d.warm ? 0.65f : 1.0f));
            glDrawArrays(GL_POINTS, 0, 1);
        }
    }
    glBindVertexArray(0);
}

bool FarGalaxies::pick(const GalaxyDesc& frame, const dvec3& ship, const dvec3& ray, double pixelsPerRadian, GalaxyHit& out) const {
    double best = 1e300;
    bool found = false;
    for (const auto& [cell, g] : galaxies_) {
        if (cell == frame.cell) continue;
        const dvec3 center = centerInFrame(frame, g.desc, ship);
        const double dist = length(center);
        const double angle = std::acos(clampd(dot(center / dist, ray), -1.0, 1.0));
        const double reach = std::max(0.5 * g.desc.params.radius / dist, kPickPixels / pixelsPerRadian);
        if (angle < reach && dist < best) {
            best = dist;
            out = {g.desc, center + ship, dist};
            found = true;
        }
    }
    return found;
}

bool FarGalaxies::containing(const GalaxyDesc& frame, const dvec3& ship, GalaxyHit& out) const {
    for (const auto& [cell, g] : galaxies_) {
        if (cell == frame.cell) continue;
        const dvec3 center = centerInFrame(frame, g.desc, ship);
        const double dist = length(center);
        if (dist < g.desc.params.radius * 1.2) {
            out = {g.desc, center + ship, dist};
            return true;
        }
    }
    return false;
}

}  // namespace wx
