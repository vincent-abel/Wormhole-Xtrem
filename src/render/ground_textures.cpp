#include "render/ground_textures.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <thread>
#include <vector>

#include "core/hash.h"
#include "core/math.h"

namespace wx {

namespace {

constexpr int kSize = 1024;

double lattice(uint64_t seed, int period, int x, int y) {
    uint64_t h = hashCombine(seed, uint64_t(period), uint64_t((x % period + period) % period), uint64_t((y % period + period) % period));
    return double(h >> 11) * (1.0 / 9007199254740992.0);
}

// Smooth noise in [0, 1] that repeats every `period` lattice cells; (u, v) in [0, 1).
double tileNoise(uint64_t seed, int period, double u, double v) {
    double x = u * period, y = v * period;
    double fx = std::floor(x), fy = std::floor(y);
    double tx = x - fx, ty = y - fy;
    tx = tx * tx * tx * (tx * (tx * 6 - 15) + 10);
    ty = ty * ty * ty * (ty * (ty * 6 - 15) + 10);
    int ix = int(fx), iy = int(fy);
    return lerp(lerp(lattice(seed, period, ix, iy), lattice(seed, period, ix + 1, iy), tx),
                lerp(lattice(seed, period, ix, iy + 1), lattice(seed, period, ix + 1, iy + 1), tx), ty);
}

double fbm(uint64_t seed, int period, int octaves, double u, double v, double gain = 0.5) {
    double sum = 0, amp = 1, norm = 0;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * tileNoise(seed + uint64_t(i) * 131, period << i, u, v);
        norm += amp;
        amp *= gain;
    }
    return sum / norm;
}

// Distances to the nearest and second nearest of one random point per cell (tileable).
void cells(uint64_t seed, int period, double u, double v, double& f1, double& f2) {
    double x = u * period, y = v * period;
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    f1 = f2 = 9.0;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            int cx = ix + dx, cy = iy + dy;
            double px = cx + lattice(seed, period, cx, cy), py = cy + lattice(seed ^ 0x9E37ull, period, cx, cy);
            double d = std::hypot(px - x, py - y);
            if (d < f1) { f2 = f1; f1 = d; }
            else if (d < f2) f2 = d;
        }
}

struct Texel {
    double r, g, b, height;
};

Texel grass(double u, double v) {
    double clumps = fbm(11, 8, 5, u, v);
    double blades = fbm(12, 96, 3, u, v * 0.45, 0.6);            // stretched: reads as blades lying one way
    double fine = fbm(13, 256, 2, u, v);
    double tone = 0.34 + 0.34 * clumps + 0.22 * blades + 0.10 * fine;
    double dry = smoothstep(0.52, 0.70, fbm(14, 6, 3, u, v));      // yellowed patches
    return {tone * (1.0 + 0.22 * dry), tone * 1.04, tone * (0.86 - 0.18 * dry), 0.45 * blades + 0.35 * clumps + 0.2 * fine};
}

Texel rock(double u, double v) {
    double warp = fbm(21, 6, 4, u, v) - 0.5;
    double f1, f2;
    cells(22, 9, u + warp * 0.05, v + warp * 0.05, f1, f2);
    double crack = 1.0 - smoothstep(0.0, 0.07, f2 - f1);          // dark seams between blocks
    double strata = 0.5 + 0.5 * std::sin((v + warp * 0.12) * 2 * kPi * 14.0);
    double grain = fbm(23, 128, 3, u, v);
    double body = fbm(24, 12, 5, u, v);
    double tone = 0.30 + 0.30 * body + 0.10 * strata + 0.18 * grain - 0.30 * crack;
    return {tone * 1.02, tone, tone * 0.97, saturate(0.55 * body + 0.15 * strata + 0.2 * grain + 0.1 * f1 - 0.55 * crack)};
}

Texel sand(double u, double v) {
    double warp = fbm(31, 5, 4, u, v) - 0.5;
    double ripples = 0.5 + 0.5 * std::sin((v + warp * 0.10 + 0.12 * u) * 2 * kPi * 26.0);
    double dunes = fbm(32, 4, 4, u, v);
    double grain = fbm(33, 512, 1, u, v);
    double tone = 0.40 + 0.12 * ripples + 0.16 * dunes + 0.14 * grain;
    return {tone * 1.03, tone, tone * 0.94, 0.45 * ripples + 0.45 * dunes + 0.1 * grain};
}

Texel snow(double u, double v) {
    double drifts = fbm(41, 5, 5, u, v);
    double crust = fbm(42, 48, 3, u, v);
    double sparkle = std::pow(fbm(43, 512, 1, u, v), 6.0);
    double tone = 0.44 + 0.10 * drifts + 0.05 * crust + 0.25 * sparkle;
    return {tone * 0.98, tone, tone * 1.04, 0.7 * drifts + 0.3 * crust};
}

Texel regolith(double u, double v) {
    double f1, f2, g1, g2;
    cells(51, 28, u, v, f1, f2);
    cells(52, 90, u, v, g1, g2);
    double pebbles = 1.0 - smoothstep(0.10, 0.32, f1);            // stones sitting on the dust
    double gravel = 1.0 - smoothstep(0.15, 0.40, g1);
    double dust = fbm(53, 10, 5, u, v);
    double grain = fbm(54, 256, 2, u, v);
    double tone = 0.34 + 0.22 * dust + 0.12 * grain + 0.14 * pebbles + 0.06 * gravel - 0.10 * smoothstep(0.30, 0.36, f1) * (1.0 - smoothstep(0.36, 0.5, f1));
    return {tone * 1.01, tone, tone * 0.98, saturate(0.35 * dust + 0.45 * pebbles + 0.15 * gravel + 0.05 * grain)};
}

Texel basalt(double u, double v) {
    double warp = fbm(61, 8, 3, u, v) - 0.5;
    double f1, f2;
    cells(62, 14, u + warp * 0.03, v + warp * 0.03, f1, f2);
    double crack = 1.0 - smoothstep(0.0, 0.05, f2 - f1);          // cooling cracks between columns
    double plate = lattice(63, 14, int(std::floor(u * 14 + f1)), int(std::floor(v * 14 + f1)));
    double pits = fbm(64, 160, 2, u, v);
    double tone = 0.36 + 0.10 * plate + 0.16 * pits - 0.28 * crack;
    return {tone, tone * 0.98, tone * 0.99, saturate(0.5 + 0.2 * plate + 0.15 * pits - 0.6 * crack)};
}

using Material = Texel (*)(double, double);
constexpr Material kMaterials[kGroundLayers] = {grass, rock, sand, snow, regolith, basalt};
// How deep the relief of each material is, as a slope scale for the normal map.
constexpr double kRelief[kGroundLayers] = {3.0, 9.0, 3.5, 1.5, 6.0, 7.0};

void setFiltering(GLenum target) {
    glGenerateMipmap(target);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY, 8.0f);
}

}  // namespace

GroundTextures makeGroundTextures() {
    const size_t layerBytes = size_t(kSize) * kSize * 4;
    std::vector<uint8_t> albedo(layerBytes * kGroundLayers), normal(layerBytes * kGroundLayers);
    std::vector<std::thread> workers;
    for (int layer = 0; layer < kGroundLayers; ++layer) {
        workers.emplace_back([&, layer] {
            uint8_t* a = albedo.data() + layerBytes * size_t(layer);
            uint8_t* n = normal.data() + layerBytes * size_t(layer);
            std::vector<float> height(size_t(kSize) * kSize);
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x) {
                    Texel t = kMaterials[layer]((x + 0.5) / kSize, (y + 0.5) / kSize);
                    size_t i = size_t(y) * kSize + size_t(x);
                    a[i * 4 + 0] = uint8_t(saturate(t.r) * 255.0);
                    a[i * 4 + 1] = uint8_t(saturate(t.g) * 255.0);
                    a[i * 4 + 2] = uint8_t(saturate(t.b) * 255.0);
                    a[i * 4 + 3] = uint8_t(saturate(t.height) * 255.0);
                    height[i] = float(t.height);
                }
            auto at = [&](int x, int y) { return double(height[size_t((y + kSize) % kSize) * kSize + size_t((x + kSize) % kSize)]); };
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x) {
                    double dx = (at(x + 1, y) - at(x - 1, y)) * kRelief[layer], dy = (at(x, y + 1) - at(x, y - 1)) * kRelief[layer];
                    dvec3 nrm = normalize(dvec3(-dx * 8.0, -dy * 8.0, 1.0));
                    size_t i = size_t(y) * kSize + size_t(x);
                    n[i * 4 + 0] = uint8_t((nrm.x * 0.5 + 0.5) * 255.0);
                    n[i * 4 + 1] = uint8_t((nrm.y * 0.5 + 0.5) * 255.0);
                    n[i * 4 + 2] = uint8_t((nrm.z * 0.5 + 0.5) * 255.0);
                    n[i * 4 + 3] = 255;
                }
        });
    }
    for (auto& w : workers) w.join();

    GroundTextures out;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glGenTextures(1, &out.albedo);
    glBindTexture(GL_TEXTURE_2D_ARRAY, out.albedo);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kSize, kSize, kGroundLayers, 0, GL_RGBA, GL_UNSIGNED_BYTE, albedo.data());
    setFiltering(GL_TEXTURE_2D_ARRAY);
    glGenTextures(1, &out.normal);
    glBindTexture(GL_TEXTURE_2D_ARRAY, out.normal);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kSize, kSize, kGroundLayers, 0, GL_RGBA, GL_UNSIGNED_BYTE, normal.data());
    setFiltering(GL_TEXTURE_2D_ARRAY);
    return out;
}

}  // namespace wx
