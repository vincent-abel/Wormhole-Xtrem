#include "render/nebula_renderer.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "render/gl_util.h"

namespace wx {

namespace {

constexpr int kNoiseSize = 64;
constexpr size_t kMaxDrawn = 160;
constexpr double kMinPixels = 4.0;
constexpr double kPickPixels = 12.0;

const char* kVs = R"(#version 450 core
out vec2 vNdc;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    vNdc = p;
    gl_Position = vec4(p, 0.0, 1.0);
})";
const char* kFs = R"(#version 450 core
in vec2 vNdc;
uniform sampler3D uNoise;
uniform vec3 uRight, uUp, uFwd, uCenter, uSeed;
uniform vec2 uTan;
uniform float uRadius, uFade;
uniform int uType, uSteps;
out vec4 oCol;
float noise(vec3 p) { return texture(uNoise, p).r; }
void main() {
    vec3 dir = normalize(uRight * (vNdc.x * uTan.x) + uUp * (vNdc.y * uTan.y) + uFwd);
    float b = dot(uCenter, dir);
    float disc = b * b - dot(uCenter, uCenter) + uRadius * uRadius;
    if (disc <= 0.0) discard;
    float s = sqrt(disc);
    float t0 = max(b - s, 0.0), t1 = b + s;
    if (t1 <= t0) discard;
    float dt = (t1 - t0) / float(uSteps);
    float stepLen = dt / uRadius;
    float jitter = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453);
    vec3 col = vec3(0.0);
    float trans = 1.0;
    for (int i = 0; i < uSteps; ++i) {
        vec3 q = (dir * (t0 + (float(i) + jitter) * dt) - uCenter) / uRadius;   // inside the unit ball
        float r = length(q);
        float n = noise(q * 0.55 + uSeed) * 0.6 + noise(q * 1.7 + uSeed.zxy) * 0.3 + noise(q * 4.3 + uSeed.yzx) * 0.1;
        float dens = 0.0, absorb = 0.5;
        vec3 emis = vec3(0.0);
        if (uType == 0) {            // emission: red hydrogen glow, hotter and pinker in the dense knots
            float wisps = noise(q * 2.6 + uSeed.yxz);
            dens = smoothstep(1.0, 0.30, r) * smoothstep(0.44, 0.60, n) * (0.35 + 1.3 * wisps) * 5.0;
            emis = mix(vec3(0.75, 0.06, 0.12), vec3(1.0, 0.50, 0.55), smoothstep(0.52, 0.70, n) * wisps * 1.6);
            emis += vec3(0.05, 0.32, 0.40) * smoothstep(0.55, 0.8, noise(q * 1.1 + uSeed.yxz + 0.37));
            absorb = 1.6;
        } else if (uType == 1) {     // reflection: wisps of dust lit by blue stars
            float wisps = noise(q * 2.3 + uSeed.yxz);
            float e = 1.0 - r * r;
            dens = e * e * smoothstep(0.42, 0.62, n) * (0.2 + 1.5 * wisps) * 3.5;
            emis = mix(vec3(0.10, 0.22, 0.75), vec3(0.45, 0.65, 1.0), wisps);
            absorb = 1.2;
        } else if (uType == 2) {     // planetary: a thin shell around a dying star, hollow inside
            float shell = exp(-pow((r - 0.66) / 0.05, 2.0));
            float halo = exp(-pow((r - 0.86) / 0.07, 2.0)) * 0.35;
            dens = (shell * (0.2 + 1.6 * n) + halo) * 2.0 + exp(-r * r * 60.0) * 1.2;
            emis = mix(vec3(0.10, 0.80, 0.65), vec3(0.95, 0.22, 0.18), smoothstep(0.66, 0.86, r));
            emis = mix(vec3(0.9, 0.95, 1.0), emis, smoothstep(0.0, 0.2, r));   // the white dwarf at the centre
            absorb = 0.3;
        } else if (uType == 3) {     // supernova remnant: thin filaments on an expanding bubble
            float shell = exp(-pow((r - 0.82) / 0.10, 2.0));
            // Filaments are the thin sheets where two noise fields cross.
            float f1 = 1.0 - smoothstep(0.0, 0.022, abs(noise(q * 2.1 + uSeed) - noise(q * 2.1 + uSeed.zxy + 0.5)));
            float f2 = 1.0 - smoothstep(0.0, 0.018, abs(noise(q * 4.7 + uSeed.yzx) - noise(q * 4.7 + uSeed + 0.31)));
            dens = shell * (f1 + 0.7 * f2) * 5.0;
            emis = mix(vec3(1.0, 0.22, 0.15), vec3(0.25, 0.75, 1.0), smoothstep(0.40, 0.60, noise(q * 1.3 + uSeed.zyx)));
            absorb = 0.05;
        } else {                     // dark: cold dust that hides what is behind
            dens = smoothstep(1.0, 0.3, r) * smoothstep(0.40, 0.68, n) * 8.0;
            emis = vec3(0.020, 0.012, 0.008);
            absorb = 3.0;
        }
        float a = dens * stepLen;
        col += trans * emis * a;
        trans *= exp(-absorb * a);
    }
    oCol = vec4(col * 1.6, 1.0 - trans) * uFade;   // premultiplied
})";

// Tileable lattice noise: three octaves whose periods divide the texture size.
std::vector<uint8_t> buildNoise() {
    const int n = kNoiseSize;
    auto lattice = [](int period, int x, int y, int z) {
        uint64_t h = hashCombine(uint64_t(period), uint64_t((x % period + period) % period), uint64_t((y % period + period) % period),
                                 uint64_t((z % period + period) % period));
        return double(h >> 11) * (1.0 / 9007199254740992.0);
    };
    auto octave = [&](int period, double x, double y, double z) {
        double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
        double tx = x - fx, ty = y - fy, tz = z - fz;
        tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty); tz = tz * tz * (3 - 2 * tz);
        int ix = int(fx), iy = int(fy), iz = int(fz);
        double x00 = lerp(lattice(period, ix, iy, iz), lattice(period, ix + 1, iy, iz), tx);
        double x10 = lerp(lattice(period, ix, iy + 1, iz), lattice(period, ix + 1, iy + 1, iz), tx);
        double x01 = lerp(lattice(period, ix, iy, iz + 1), lattice(period, ix + 1, iy, iz + 1), tx);
        double x11 = lerp(lattice(period, ix, iy + 1, iz + 1), lattice(period, ix + 1, iy + 1, iz + 1), tx);
        return lerp(lerp(x00, x10, ty), lerp(x01, x11, ty), tz);
    };
    std::vector<uint8_t> data(size_t(n) * n * n);
    for (int z = 0; z < n; ++z)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                double v = 0, amp = 0.5;
                for (int period = 4; period <= 32; period *= 2) {
                    double s = double(period) / n;
                    v += amp * octave(period, x * s, y * s, z * s);
                    amp *= 0.5;
                }
                data[size_t((z * n + y) * n + x)] = uint8_t(clampd(v / 0.9375, 0.0, 1.0) * 255.0);
            }
    return data;
}

}  // namespace

NebulaRenderer::NebulaRenderer() {
    program_ = makeProgram("nebula", kVs, kFs);
    glGenVertexArrays(1, &vao_);
    std::vector<uint8_t> data = buildNoise();
    glGenTextures(1, &noise_);
    glBindTexture(GL_TEXTURE_3D, noise_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, kNoiseSize, kNoiseSize, kNoiseSize, 0, GL_RED, GL_UNSIGNED_BYTE, data.data());
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
}

NebulaRenderer::~NebulaRenderer() {
    glDeleteTextures(1, &noise_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
}

void NebulaRenderer::draw(const std::vector<Nebula>& nebulae, const dvec3& cam, const Basis& basis, double tanHalfFovY, double aspect,
                          double pixelsPerRadian, int viewportW, int viewportH) {
    struct Item {
        double dist;
        size_t index;
    };
    std::vector<Item> visible;
    for (size_t i = 0; i < nebulae.size(); ++i) {
        const dvec3 rel = nebulae[i].pos - cam;
        const double dist = length(rel);
        if (dist > nebulae[i].radius && dot(rel, basis.fwd) < -nebulae[i].radius) continue;
        if (dist > nebulae[i].radius && nebulae[i].radius / dist * pixelsPerRadian < kMinPixels) continue;
        visible.push_back({dist, i});
    }
    if (visible.empty()) return;
    std::sort(visible.begin(), visible.end(), [](const Item& a, const Item& b) { return a.dist < b.dist; });
    if (visible.size() > kMaxDrawn) visible.resize(kMaxDrawn);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    glUseProgram(program_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(program_, "uNoise", 0);
    setVec3(program_, "uRight", basis.right);
    setVec3(program_, "uUp", basis.up);
    setVec3(program_, "uFwd", basis.fwd);
    const double tanX = tanHalfFovY * aspect;
    glUniform2f(glGetUniformLocation(program_, "uTan"), float(tanX), float(tanHalfFovY));
    glBindVertexArray(vao_);
    // Far to near, so near gas blends over far gas.
    for (auto it = visible.rbegin(); it != visible.rend(); ++it) {
        const Nebula& n = nebulae[it->index];
        const dvec3 rel = n.pos - cam;
        const double z = dot(rel, basis.fwd);
        // Screen rectangle that surely contains the sphere; the whole screen when the ship is close.
        int x0 = 0, y0 = 0, x1 = viewportW, y1 = viewportH;
        if (z > n.radius * 1.5) {
            double cx = (dot(rel, basis.right) / (z * tanX) * 0.5 + 0.5) * viewportW;
            double cy = (dot(rel, basis.up) / (z * tanHalfFovY) * 0.5 + 0.5) * viewportH;
            double half = n.radius / (z - n.radius) * pixelsPerRadian * 1.6 + 2.0;
            x0 = std::clamp(int(cx - half), 0, viewportW); x1 = std::clamp(int(cx + half) + 1, 0, viewportW);
            y0 = std::clamp(int(cy - half), 0, viewportH); y1 = std::clamp(int(cy + half) + 1, 0, viewportH);
            if (x1 <= x0 || y1 <= y0) continue;
        }
        glScissor(x0, y0, x1 - x0, y1 - y0);
        const double pixels = n.radius / std::max(it->dist, n.radius * 0.5) * pixelsPerRadian;
        setVec3(program_, "uCenter", rel);
        setFloat(program_, "uRadius", n.radius);
        setInt(program_, "uType", int(n.type));
        setInt(program_, "uSteps", pixels < 40.0 ? 16 : (pixels < 150.0 ? 24 : 40));
        // Too small to show any structure: fade out instead of flickering as a dot.
        setFloat(program_, "uFade", smoothstep(4.0, 14.0, pixels));
        Rng rng(n.seed);
        glUniform3f(glGetUniformLocation(program_, "uSeed"), float(rng.uniform()), float(rng.uniform()), float(rng.uniform()));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_SCISSOR_TEST);
    glBindVertexArray(0);
}

bool NebulaRenderer::pick(const std::vector<Nebula>& nebulae, const dvec3& cam, const dvec3& ray, double pixelsPerRadian, NebulaHit& out) {
    double best = 1e300;
    bool found = false;
    for (size_t i = 0; i < nebulae.size(); ++i) {
        const dvec3 rel = nebulae[i].pos - cam;
        const double dist = length(rel);
        if (dist < nebulae[i].radius || nebulae[i].radius / dist * pixelsPerRadian < 3.0) continue;
        const double angle = std::acos(clampd(dot(rel / dist, ray), -1.0, 1.0));
        if (angle < std::max(0.6 * nebulae[i].radius / dist, kPickPixels / pixelsPerRadian) && dist < best) {
            best = dist;
            out = {i, dist};
            found = true;
        }
    }
    return found;
}

}  // namespace wx
