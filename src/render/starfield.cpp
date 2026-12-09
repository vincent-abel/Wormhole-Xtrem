#include "render/starfield.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <thread>

#include "core/hash.h"
#include "render/gl_util.h"

namespace wx {

namespace {

// Radius, in cells, of the region kept loaded around the ship for the three streamed levels.
constexpr int kLoadRadius[3] = {3, 4, 3};
constexpr size_t kMaxPendingCells = 384;
constexpr size_t kGlowSprites = 72000;
constexpr double kPickPixels = 14.0;
constexpr double kMinPickIntensity = 0.02;

const char* kStarVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in float aLum; layout(location=2) in vec4 aCol;
uniform mat4 uViewProj;
uniform vec3 uOffA, uOffB, uHide;
uniform float uExposure, uFadeRadius, uUnit;
out vec4 vCol;
void main() {
    vec3 w = (aPos + uOffA) + uOffB;
    float d2 = max(dot(w * uUnit, w * uUnit), 1e-24);
    float intensity = uExposure * aLum / d2;
    if (uFadeRadius > 0.0) intensity *= 1.0 - smoothstep(0.7 * uFadeRadius, uFadeRadius, sqrt(d2));
    if (intensity < 0.003 || aPos == uHide) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); gl_PointSize = 1.0; vCol = vec4(0.0); return; }
    // A star is a point of light however bright it is: its sprite grows slowly with its brightness
    // and never becomes a disc, so that a giant far away does not look like a sun close by. The one
    // star that is near enough to be a disc is drawn apart, with its glare.
    float size = clamp(1.4 + 1.15 * log(1.0 + intensity), 1.5, 9.0);
    float brightness = intensity < 1.0 ? intensity : 1.0 + 0.8 * log(intensity);
    vCol = vec4(mix(aCol.rgb, vec3(1.0), 0.15) * brightness, size);
    gl_Position = uViewProj * vec4(w, 1.0);
    gl_PointSize = size;
})";
const char* kStarFs = R"(#version 450 core
in vec4 vCol;
out vec4 oCol;
void main() {
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard;
    // Tight core plus a soft halo that only matters for large (bright) sprites.
    float core = exp(-r2 * (2.0 + vCol.a * vCol.a * 0.08));
    float halo = exp(-r2 * 4.0) * 0.35;
    oCol = vec4(vCol.rgb * (core + halo) * (1.0 - r2), 1.0);
})";
// The glare of the star of the system the ship is in: a blinding centre, a halo that falls off fast,
// and the thin spikes a bright point throws in any lens or eye.
const char* kGlareVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uPos;      // the star, relative to the camera
uniform vec2 uSize;     // half size of the glare on screen, in clip units
out vec2 vP;
void main() {
    vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)) * 2.0 - 1.0;
    vec4 c = uViewProj * vec4(uPos, 1.0);
    vP = corner;
    if (c.w <= 0.0) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
    gl_Position = vec4(c.xy / c.w + corner * uSize, c.z / c.w, 1.0);
})";
const char* kGlareFs = R"(#version 450 core
in vec2 vP;
uniform vec3 uColor;
uniform float uStrength;
uniform float uDisc;     // radius of the star's disc, in the units of vP
uniform float uCore;     // 0..1, how much of the white heart is left
out vec4 oCol;
void main() {
    // The glare starts at the edge of the disc and not at its centre, so the light seen grows with the
    // disc as the ship comes near, instead of hiding it under a patch of one size.
    float r = max(length(vP) - uDisc, 0.0) / (1.0 - uDisc);
    if (r > 1.0) discard;
    float edge = 1.0 - smoothstep(0.7, 1.0, r);
    float core = (exp(-r * r * 260.0) * 7.0 + exp(-r * r * 38.0) * 1.6) * uCore;
    float away = 1.0 - r;
    float halo = 0.45 / (1.0 + 60.0 * r * r) * away * away + 0.03 * away * away * away;
    float angle = atan(vP.y, vP.x);
    float spikes = (pow(abs(cos(angle)), 220.0) + pow(abs(sin(angle)), 220.0)) * exp(-r * 4.5) * 0.55
                 + pow(abs(cos(angle * 2.0)), 400.0) * exp(-r * 9.0) * 0.20;
    vec3 col = mix(uColor, vec3(1.0), 0.35) * (halo + spikes) + vec3(1.0) * core;
    oCol = vec4(col * uStrength * edge, 1.0);
})";
const char* kGlowVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in float aRadius; layout(location=2) in float aBright; layout(location=3) in vec4 aCol;
uniform mat4 uViewProj;
uniform vec3 uCamHi, uCamLo;
uniform float uPixelsPerUnit, uGain;
out vec4 vCol;
void main() {
    vec3 w = (aPos - uCamHi) - uCamLo;
    float d = max(length(w), 1.0);
    float size = 2.0 * aRadius * uPixelsPerUnit / d;
    float shown = min(size, 1024.0);
    // A cloud is the light of stars too far to be seen one by one. From nearby those stars are drawn
    // themselves, so the cloud thins out and vanishes: there is no fog around the ship.
    float fade = smoothstep(1.0 * aRadius, 6.0 * aRadius, d);
    vCol = vec4(aCol.rgb * aBright * uGain * fade, 1.0);
    gl_Position = uViewProj * vec4(w, 1.0);
    gl_PointSize = shown;
})";
const char* kGlowFs = R"(#version 450 core
in vec4 vCol;
out vec4 oCol;
void main() {
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard;
    oCol = vec4(vCol.rgb * exp(-r2 * 3.5) * (1.0 - r2), 1.0);
})";

StarVertex makeVertex(float x, float y, float z, const Star& s) {
    float rgb[3];
    temperatureToRgb(double(s.temp), rgb);
    return {x, y, z, s.lum, uint8_t(rgb[0] * 255.0f), uint8_t(rgb[1] * 255.0f), uint8_t(rgb[2] * 255.0f), 255};
}

void setupStarVao(GLuint vao, GLuint vbo) {
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(StarVertex), reinterpret_cast<void*>(offsetof(StarVertex, x)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(StarVertex), reinterpret_cast<void*>(offsetof(StarVertex, lum)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(StarVertex), reinterpret_cast<void*>(offsetof(StarVertex, r)));
    glBindVertexArray(0);
}

// True when a sphere may contain a point within `pixels` of the ray on screen.
bool sphereNearRay(const dvec3& center, double radius, const dvec3& ray, double pixelsPerRadian, double pixels) {
    double along = dot(center, ray);
    if (along < -radius) return false;
    double perp2 = dot(center, center) - along * along;
    double reach = radius + pixels / pixelsPerRadian * (std::fabs(along) + radius);
    return perp2 <= reach * reach;
}

}  // namespace

Starfield::Starfield(std::shared_ptr<const GalaxyData> data, JobSystem& jobs) : data_(std::move(data)), jobs_(jobs) {
    starProgram_ = makeProgram("stars", kStarVs, kStarFs);
    glowProgram_ = makeProgram("glow", kGlowVs, kGlowFs);
    glareProgram_ = makeProgram("glare", kGlareVs, kGlareFs);
    glGenVertexArrays(1, &glareVao_);
    offsets_.resize(3);
    for (int level = 0; level < 3; ++level) {
        int r = kLoadRadius[level];
        for (int x = -r; x <= r; ++x)
            for (int y = -r; y <= r; ++y)
                for (int z = -r; z <= r; ++z)
                    if (x * x + y * y + z * z <= (r + 0.5) * (r + 0.5)) offsets_[size_t(level)].push_back({level, x, y, z});
        std::sort(offsets_[size_t(level)].begin(), offsets_[size_t(level)].end(), [](const CellKey& a, const CellKey& b) {
            return a.x * a.x + a.y * a.y + a.z * a.z < b.x * b.x + b.y * b.y + b.z * b.z;
        });
    }
    glGenVertexArrays(1, &singleVao_);
    glGenBuffers(1, &singleVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, singleVbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(StarVertex), nullptr, GL_DYNAMIC_DRAW);
    setupStarVao(singleVao_, singleVbo_);

    brightCount_ = data_->brightVertices.size();
    glGenVertexArrays(1, &brightVao_);
    glGenBuffers(1, &brightVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, brightVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(brightCount_ * sizeof(StarVertex)), data_->brightVertices.data(), GL_STATIC_DRAW);
    setupStarVao(brightVao_, brightVbo_);

    glowCount_ = data_->glowVertices.size();
    glGenVertexArrays(1, &glowVao_);
    glGenBuffers(1, &glowVbo_);
    glBindVertexArray(glowVao_);
    glBindBuffer(GL_ARRAY_BUFFER, glowVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(glowCount_ * sizeof(GlowVertex)), data_->glowVertices.data(), GL_STATIC_DRAW);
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

Starfield::~Starfield() {
    for (auto& [key, cell] : cells_) releaseCell(cell);
    glDeleteBuffers(1, &brightVbo_);
    glDeleteVertexArrays(1, &brightVao_);
    glDeleteBuffers(1, &glowVbo_);
    glDeleteVertexArrays(1, &glowVao_);
    glDeleteBuffers(1, &singleVbo_);
    glDeleteVertexArrays(1, &singleVao_);
    glDeleteProgram(starProgram_);
    glDeleteProgram(glowProgram_);
    glDeleteProgram(glareProgram_);
    glDeleteVertexArrays(1, &glareVao_);
}

void Starfield::releaseCell(Cell& cell) {
    if (cell.vbo) glDeleteBuffers(1, &cell.vbo);
    if (cell.vao) glDeleteVertexArrays(1, &cell.vao);
    cell.vbo = cell.vao = 0;
}

std::shared_ptr<const GalaxyData> buildGalaxyData(std::shared_ptr<const Galaxy> galaxy) {
    auto data = std::make_shared<GalaxyData>();
    data->galaxy = galaxy;
    const int level = kLevels - 1;
    const int half = galaxy->brightHalfExtent(), halfY = galaxy->brightHalfExtentY();
    const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    struct Part {
        std::vector<std::pair<CellKey, std::vector<Star>>> cells;
        std::vector<Nebula> nebulae;
    };
    std::vector<Part> parts(threads);
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < threads; ++t) {
        workers.emplace_back([&, t] {
            for (int x = -half + int(t); x < half; x += int(threads))
                for (int y = -halfY; y < halfY; ++y)
                    for (int z = -half; z < half; ++z) {
                        CellKey key{level, x, y, z};
                        auto stars = galaxy->generateCell(key);
                        if (!stars.empty()) parts[t].cells.emplace_back(key, std::move(stars));
                        auto nebulae = galaxy->generateNebulae(key);
                        parts[t].nebulae.insert(parts[t].nebulae.end(), nebulae.begin(), nebulae.end());
                    }
        });
    }
    for (auto& w : workers) w.join();

    // Each thread walked its own slabs in a fixed order, and the parts are merged in thread order after
    // sorting by cell, so the result does not depend on timing or on the number of cores.
    std::vector<std::pair<CellKey, std::vector<Star>>> cells;
    for (auto& part : parts) {
        cells.insert(cells.end(), std::make_move_iterator(part.cells.begin()), std::make_move_iterator(part.cells.end()));
        data->nebulae.insert(data->nebulae.end(), part.nebulae.begin(), part.nebulae.end());
    }
    auto cellLess = [](const CellKey& a, const CellKey& b) { return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z; };
    std::sort(cells.begin(), cells.end(), [&](const auto& a, const auto& b) { return cellLess(a.first, b.first); });
    std::sort(data->nebulae.begin(), data->nebulae.end(), [](const Nebula& a, const Nebula& b) { return a.seed != b.seed ? a.seed < b.seed : a.pos.x < b.pos.x; });
    for (auto& [key, stars] : cells) {
        for (const Star& s : stars) {
            dvec3 p = Galaxy::starPosition(key, s);
            data->brightVertices.push_back(makeVertex(float(p.x), float(p.y), float(p.z), s));
        }
        data->bright.emplace(key, std::move(stars));
    }
    for (const GlowSprite& g : galaxy->glowCloud(kGlowSprites))
        data->glowVertices.push_back({g.x, g.y, g.z, g.radius, g.brightness, g.r, g.g, g.b, 255});
    return data;
}

void Starfield::update(const dvec3& cam) {
    // Finished cells.
    std::vector<std::pair<CellKey, std::vector<Star>>> done;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        done.swap(shared_->done);
    }
    for (auto& [key, stars] : done) {
        pending_.erase(key);
        Cell cell;
        cell.stars = std::move(stars);
        if (!cell.stars.empty()) {
            std::vector<StarVertex> verts;
            verts.reserve(cell.stars.size());
            for (const Star& s : cell.stars) verts.push_back(makeVertex(s.x, s.y, s.z, s));
            glGenVertexArrays(1, &cell.vao);
            glGenBuffers(1, &cell.vbo);
            glBindBuffer(GL_ARRAY_BUFFER, cell.vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(StarVertex)), verts.data(), GL_STATIC_DRAW);
            setupStarVao(cell.vao, cell.vbo);
        }
        loadedStars_ += cell.stars.size();
        auto [it, inserted] = cells_.emplace(key, std::move(cell));
        if (!inserted) {
            loadedStars_ -= it->second.stars.size();
        }
    }

    CellKey center[3];
    for (int level = 0; level < 3; ++level) center[level] = Galaxy::cellAt(level, cam);

    // Drop what is out of range.
    for (auto it = cells_.begin(); it != cells_.end();) {
        const CellKey& k = it->first;
        const CellKey& c = center[k.level];
        int r = kLoadRadius[k.level] + 1;
        if (std::abs(k.x - c.x) > r || std::abs(k.y - c.y) > r || std::abs(k.z - c.z) > r) {
            loadedStars_ -= it->second.stars.size();
            releaseCell(it->second);
            it = cells_.erase(it);
        } else {
            ++it;
        }
    }

    // Request what is missing, nearest first.
    for (int level = 0; level < 3; ++level) {
        for (const CellKey& off : offsets_[size_t(level)]) {
            if (pending_.size() >= kMaxPendingCells) return;
            CellKey key{level, center[level].x + off.x, center[level].y + off.y, center[level].z + off.z};
            if (cells_.count(key) || pending_.count(key)) continue;
            if (!data_->galaxy->cellInsideGalaxy(key)) {
                cells_.emplace(key, Cell{});
                continue;
            }
            pending_.insert(key);
            jobs_.submit([shared = shared_, galaxy = data_->galaxy, key] {
                auto stars = galaxy->generateCell(key);
                std::lock_guard<std::mutex> lock(shared->mutex);
                shared->done.emplace_back(key, std::move(stars));
            });
        }
    }
}

bool Starfield::idle() const {
    if (!pending_.empty()) return false;
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->done.empty();
}

void Starfield::draw(const dvec3& cam, const Mat4& viewProj, double exposure, double pixelsPerRadian, const StarId* hidden, double glowGain) {
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_PROGRAM_POINT_SIZE);

    const dvec3 camHi(double(float(cam.x)), double(float(cam.y)), double(float(cam.z)));
    const dvec3 camLo = cam - camHi;

    glUseProgram(glowProgram_);
    setMat4(glowProgram_, "uViewProj", viewProj);
    setVec3(glowProgram_, "uCamHi", camHi);
    setVec3(glowProgram_, "uCamLo", camLo);
    setFloat(glowProgram_, "uPixelsPerUnit", pixelsPerRadian);
    setFloat(glowProgram_, "uGain", 0.022 * glowGain);
    glBindVertexArray(glowVao_);
    glDrawArrays(GL_POINTS, 0, GLsizei(glowCount_));

    glUseProgram(starProgram_);
    setMat4(starProgram_, "uViewProj", viewProj);
    setFloat(starProgram_, "uExposure", exposure);
    setFloat(starProgram_, "uUnit", 1.0);
    const dvec3 nothing(1e30, 1e30, 1e30);

    // Brightest level: absolute float positions, camera subtracted in two steps to keep precision.
    setVec3(starProgram_, "uOffA", -camHi);
    setVec3(starProgram_, "uOffB", -camLo);
    setFloat(starProgram_, "uFadeRadius", 0.0);
    dvec3 hide = nothing;
    if (hidden && hidden->cell.level == kLevels - 1) {
        Star s;
        if (find(*hidden, s)) {
            dvec3 p = Galaxy::starPosition(hidden->cell, s);
            hide = {double(float(p.x)), double(float(p.y)), double(float(p.z))};
        }
    }
    setVec3(starProgram_, "uHide", hide);
    glBindVertexArray(brightVao_);
    glDrawArrays(GL_POINTS, 0, GLsizei(brightCount_));

    setVec3(starProgram_, "uOffB", dvec3(0, 0, 0));
    setVec3(starProgram_, "uHide", nothing);
    for (const auto& [key, cell] : cells_) {
        if (!cell.vao) continue;
        setVec3(starProgram_, "uOffA", Galaxy::cellOrigin(key) - cam);
        setFloat(starProgram_, "uFadeRadius", kLoadRadius[key.level] * kCellSize[key.level]);
        const bool hasHidden = hidden && hidden->cell == key && hidden->index < cell.stars.size();
        if (hasHidden) {
            const Star& s = cell.stars[hidden->index];
            setVec3(starProgram_, "uHide", dvec3(double(s.x), double(s.y), double(s.z)));
        }
        glBindVertexArray(cell.vao);
        glDrawArrays(GL_POINTS, 0, GLsizei(cell.stars.size()));
        if (hasHidden) setVec3(starProgram_, "uHide", nothing);
    }
    glBindVertexArray(0);
}

void Starfield::drawGlare(const dvec3& relativeKm, double temp, double light, const Mat4& viewProj, double aspect, double discHalf) {
    if (light <= 0) return;
    // `light` is what the star sends to where the ship is, 1 being the Sun seen from the Earth. The
    // eye's answer grows with its fourth root: the glare is already there at the edge of a system and
    // fills a good part of the view from close by.
    const double seen = std::min(std::pow(light, 0.25), 1.6);
    const double reach = clampd(0.05 + 0.36 * seen, 0.05, 0.92);
    // The glare is what a point too bright for the eye becomes. As the disc grows into something that
    // can be looked at, the white heart goes, then the halo and the spikes: against a star that fills
    // the view there is no glare left, only its surface and its corona.
    const double stop = starDiscStop(discHalf);
    const double core = 1.0 - stop;
    const double veil = (1.0 - 0.93 * stop) * (1.0 - smoothstep(0.9, 1.8, discHalf));
    if (veil <= 0.0) return;
    const double half = reach + discHalf;
    float rgb[3];
    temperatureToRgb(temp, rgb);
    // At the star's own distance: a planet or a mountain in front hides the glare, and so does the
    // star's disc, which is drawn before it and shows through.
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(glareProgram_);
    setMat4(glareProgram_, "uViewProj", viewProj);
    setVec3(glareProgram_, "uPos", relativeKm);
    glUniform2f(glGetUniformLocation(glareProgram_, "uSize"), float(half / aspect), float(half));
    glUniform3f(glGetUniformLocation(glareProgram_, "uColor"), rgb[0], rgb[1], rgb[2]);
    setFloat(glareProgram_, "uStrength", (0.45 + 1.4 * seen) * veil);
    setFloat(glareProgram_, "uDisc", discHalf / half);
    setFloat(glareProgram_, "uCore", core / veil);
    glBindVertexArray(glareVao_);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
}

void Starfield::drawSingle(const dvec3& relativeKm, double lum, double temp, const Mat4& viewProj, double exposure) {
    Star s{0, 0, 0, float(lum), float(temp), 0, StarClass::G};
    StarVertex v = makeVertex(0, 0, 0, s);
    // Depth-tested against the planets, so a planet or a mountain can hide the star's glare.
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_PROGRAM_POINT_SIZE);
    glUseProgram(starProgram_);
    setMat4(starProgram_, "uViewProj", viewProj);
    setFloat(starProgram_, "uExposure", exposure);
    setFloat(starProgram_, "uUnit", 1.0 / kLyKm);
    setVec3(starProgram_, "uOffA", relativeKm);
    setVec3(starProgram_, "uOffB", dvec3(0, 0, 0));
    setVec3(starProgram_, "uHide", dvec3(1e30, 1e30, 1e30));
    setFloat(starProgram_, "uFadeRadius", 0.0);
    glBindBuffer(GL_ARRAY_BUFFER, singleVbo_);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof v, &v);
    glBindVertexArray(singleVao_);
    glDrawArrays(GL_POINTS, 0, 1);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
}

const std::vector<Star>* Starfield::cellStars(const CellKey& key) const {
    if (key.level == kLevels - 1) {
        auto it = data_->bright.find(key);
        return it == data_->bright.end() ? nullptr : &it->second;
    }
    auto it = cells_.find(key);
    return it == cells_.end() ? nullptr : &it->second.stars;
}

bool Starfield::find(const StarId& id, Star& out) const {
    const auto* stars = cellStars(id.cell);
    if (!stars || id.index >= stars->size()) return false;
    out = (*stars)[id.index];
    return true;
}

bool Starfield::pick(const dvec3& cam, const dvec3& ray, double pixelsPerRadian, double exposure, StarHit& out) const {
    double bestScore = 1e30;
    bool found = false;
    auto scan = [&](const CellKey& key, const std::vector<Star>& stars, double fadeRadius) {
        const double size = kCellSize[key.level];
        const dvec3 origin = Galaxy::cellOrigin(key) - cam;
        if (!sphereNearRay(origin + dvec3(size, size, size) * 0.5, size * 0.87, ray, pixelsPerRadian, kPickPixels)) return;
        for (uint32_t i = 0; i < stars.size(); ++i) {
            const Star& s = stars[i];
            dvec3 w = origin + dvec3(double(s.x), double(s.y), double(s.z));
            double along = dot(w, ray);
            if (along <= 0) continue;
            double d2 = dot(w, w);
            double intensity = exposure * double(s.lum) / d2;
            if (intensity < kMinPickIntensity) continue;
            double d = std::sqrt(d2);
            if (fadeRadius > 0) {
                intensity *= 1.0 - smoothstep(0.7 * fadeRadius, fadeRadius, d);
                if (intensity < kMinPickIntensity) continue;
            }
            double pixels = std::sqrt(std::max(0.0, d2 - along * along)) / along * pixelsPerRadian;
            if (pixels > kPickPixels) continue;
            double score = pixels - 5.0 * std::min(1.0, intensity);
            if (score < bestScore) {
                bestScore = score;
                out = {{key, i}, s, Galaxy::starPosition(key, s), d, pixels};
                found = true;
            }
        }
    };
    for (const auto& [key, cell] : cells_) scan(key, cell.stars, kLoadRadius[key.level] * kCellSize[key.level]);
    for (const auto& [key, stars] : data_->bright) scan(key, stars, 0.0);
    return found;
}

bool Starfield::nearest(const dvec3& cam, StarHit& out) const {
    double best = 1e30;
    bool found = false;
    for (int level = 0; level < kLevels; ++level) {
        CellKey c = Galaxy::cellAt(level, cam);
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y)
                for (int z = -1; z <= 1; ++z) {
                    CellKey key{level, c.x + x, c.y + y, c.z + z};
                    const auto* stars = cellStars(key);
                    if (!stars) continue;
                    for (uint32_t i = 0; i < stars->size(); ++i) {
                        dvec3 p = Galaxy::starPosition(key, (*stars)[i]);
                        double d = length(p - cam);
                        if (d < best) {
                            best = d;
                            out = {{key, i}, (*stars)[i], p, d, 0.0};
                            found = true;
                        }
                    }
                }
    }
    return found;
}

}  // namespace wx
