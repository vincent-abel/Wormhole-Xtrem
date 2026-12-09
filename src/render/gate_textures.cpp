#include "render/gate_textures.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <future>
#include <thread>
#include <vector>

#include "core/disk_cache.h"
#include "core/math.h"
#include "planet/site.h"
#include "render/figure_assets.h"

namespace wx {

namespace {

constexpr int kSize = 2048;
constexpr int kSignW = 384, kSignH = 256;

uint32_t hash2(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
float lattice(uint32_t seed, int px, int py, int x, int y) {
    return float(hash2(uint32_t((x % px + px) % px), uint32_t((y % py + py) % py), seed) >> 8) * (1.0f / 16777216.0f);
}
// Smooth noise in [0, 1] that repeats after px cells along u and py cells along v; (u, v) in [0, 1).
float noise(uint32_t seed, int px, int py, float u, float v) {
    float x = u * float(px), y = v * float(py);
    float fx = std::floor(x), fy = std::floor(y);
    float tx = x - fx, ty = y - fy;
    tx = tx * tx * tx * (tx * (tx * 6 - 15) + 10);
    ty = ty * ty * ty * (ty * (ty * 6 - 15) + 10);
    int ix = int(fx), iy = int(fy);
    float a = lattice(seed, px, py, ix, iy), b = lattice(seed, px, py, ix + 1, iy);
    float c = lattice(seed, px, py, ix, iy + 1), d = lattice(seed, px, py, ix + 1, iy + 1);
    return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * ty;
}
float fbm(uint32_t seed, int period, int octaves, float u, float v, float gain = 0.5f) {
    float sum = 0, amp = 1, norm = 0;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * noise(seed + uint32_t(i) * 131u, period << i, period << i, u, v);
        norm += amp;
        amp *= gain;
    }
    return sum / norm;
}
// Distance to the nearest of one random point per cell (tileable), and a random number of that cell.
float cells(uint32_t seed, int period, float u, float v, float& id) {
    float x = u * float(period), y = v * float(period);
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    float best = 9.0f;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            int cx = ix + dx, cy = iy + dy;
            float px = float(cx) + lattice(seed, period, period, cx, cy), py = float(cy) + lattice(seed ^ 0x9E37u, period, period, cx, cy);
            float d = std::hypot(px - x, py - y);
            if (d < best) { best = d; id = lattice(seed ^ 0x51EDu, period, period, cx, cy); }
        }
    return best;
}
float smooth(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

struct Texel {
    float r, g, b;        // colour
    float metal, rough, ao, height;
};

// Cast alloy, dark, pitted by the casting, scratched and worn bright on its high spots, with brown
// oxide in the hollows.
Texel alloy(float u, float v) {
    const float cast = fbm(11, 5, 5, u, v);
    const float grain = fbm(12, 160, 3, u, v);
    float pitId = 0;
    const float pitDist = cells(13, 56, u, v, pitId);
    const float pit = (1.0f - smooth(0.06f, 0.30f, pitDist)) * smooth(0.45f, 0.75f, pitId) * smooth(0.40f, 0.60f, fbm(14, 7, 3, u, v));
    // Scratches run along the two diagonals and across; each is a thin streak of stretched noise.
    const float a = u + v, b = u - v + 1.0f;
    const float scratch = std::max({smooth(0.88f, 0.97f, noise(15, 3, 420, a - std::floor(a), b - std::floor(b))),
                                    smooth(0.89f, 0.97f, noise(16, 380, 4, a - std::floor(a), b - std::floor(b))),
                                    smooth(0.90f, 0.98f, noise(17, 5, 610, u, v))}) * 0.7f;
    const float oxide = smooth(0.58f, 0.74f, fbm(18, 11, 5, u, v) + 0.30f * pit - 0.25f * (cast - 0.5f));
    const float worn = smooth(0.56f, 0.72f, cast) * (1.0f - oxide);
    Texel t;
    t.height = 0.55f * cast + 0.07f * grain - 0.30f * pit - 0.05f * scratch + 0.03f * oxide;
    const float tone = 0.80f + 0.45f * fbm(19, 9, 4, u, v);
    const float dark[3] = {0.115f, 0.118f, 0.125f}, bright[3] = {0.30f, 0.31f, 0.33f}, rust[3] = {0.145f, 0.105f, 0.075f};
    float rgb[3];
    for (int i = 0; i < 3; ++i) {
        float c = dark[i] * tone;
        c += (bright[i] - c) * (0.55f * worn + 0.75f * scratch);
        c += (rust[i] * (0.7f + 0.6f * grain) - c) * oxide * 0.7f;
        c *= 1.0f - 0.45f * pit;
        rgb[i] = c;
    }
    t.r = rgb[0]; t.g = rgb[1]; t.b = rgb[2];
    t.metal = 1.0f - 0.75f * oxide;
    t.rough = std::clamp(0.46f + 0.34f * oxide - 0.16f * worn - 0.14f * scratch + 0.20f * (grain - 0.5f) + 0.2f * pit, 0.18f, 0.95f);
    t.ao = 1.0f - 0.55f * pit - 0.15f * oxide;
    return t;
}

// Dressed stone: a grey-brown rock with grains, the marks of the chisel, small holes, a few fine
// cracks, and lichen in patches.
Texel stone(float u, float v) {
    const float body = fbm(31, 4, 7, u, v, 0.55f);
    const float fine = fbm(32, 220, 3, u, v);
    const float chisel = std::fabs(2.0f * noise(33, 10, 150, u, v) - 1.0f);
    float holeId = 0;
    const float holeDist = cells(34, 44, u, v, holeId);
    const float hole = (1.0f - smooth(0.05f, 0.22f, holeDist)) * smooth(0.55f, 0.80f, holeId);
    const float vein = std::fabs(fbm(35, 3, 6, u, v, 0.6f) - 0.5f);
    const float crack = (1.0f - smooth(0.0f, 0.012f, vein)) * smooth(0.48f, 0.62f, fbm(36, 5, 3, u, v));
    float grainId = 0;
    const float grainDist = cells(37, 300, u, v, grainId);
    const float speck = (1.0f - smooth(0.15f, 0.45f, grainDist));
    const float lichen = smooth(0.66f, 0.78f, fbm(38, 7, 5, u, v)) * smooth(0.35f, 0.6f, fine);
    Texel t;
    t.height = 0.50f * body + 0.10f * fine + 0.10f * (1.0f - chisel) - 0.40f * hole - 0.45f * crack + 0.04f * speck * (grainId - 0.5f);
    const float tone = 0.72f + 0.55f * body;
    const float base[3] = {0.47f, 0.45f, 0.42f}, moss[3] = {0.36f, 0.38f, 0.22f};
    float rgb[3];
    for (int i = 0; i < 3; ++i) {
        float c = base[i] * tone * (0.9f + 0.2f * fine);
        c *= 1.0f + speck * (grainId - 0.45f) * 0.55f;
        c *= 1.0f - 0.55f * hole - 0.65f * crack - 0.10f * (1.0f - chisel);
        c += (moss[i] * (0.7f + 0.5f * fine) - c) * lichen * 0.6f;
        rgb[i] = c;
    }
    // A warm cast where the stone is densest.
    rgb[0] *= 1.0f + 0.06f * (body - 0.5f);
    rgb[2] *= 1.0f - 0.08f * (body - 0.5f);
    t.r = rgb[0]; t.g = rgb[1]; t.b = rgb[2];
    t.metal = 0.0f;
    t.rough = std::clamp(0.86f + 0.10f * (fine - 0.5f) - 0.10f * speck * grainId + 0.08f * lichen, 0.55f, 1.0f);
    t.ao = 1.0f - 0.65f * hole - 0.7f * crack;
    return t;
}

uint8_t byte(float v) { return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

// Runs fn(row) for every row, on all the processor's threads.
void rows(int count, const std::function<void(int)>& fn) {
    const int threads = int(std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (int y = t; y < count; y += threads) fn(y);
        });
    for (std::thread& th : pool) th.join();
}

// Fills one layer of the two material arrays. `relief` is the height of the surface's features in
// texels, which sets how steep the normals are.
void material(Texel (*fn)(float, float), float relief, std::vector<uint8_t>& albedo, std::vector<uint8_t>& normal) {
    std::vector<Texel> texels(size_t(kSize) * kSize);
    rows(kSize, [&](int y) {
        for (int x = 0; x < kSize; ++x) texels[size_t(y) * kSize + size_t(x)] = fn((float(x) + 0.5f) / kSize, (float(y) + 0.5f) / kSize);
    });
    albedo.resize(size_t(kSize) * kSize * 4);
    normal.resize(size_t(kSize) * kSize * 4);
    rows(kSize, [&](int y) {
        for (int x = 0; x < kSize; ++x) {
            auto at = [&](int ax, int ay) -> const Texel& { return texels[size_t((ay + kSize) % kSize) * kSize + size_t((ax + kSize) % kSize)]; };
            const Texel& t = at(x, y);
            const float dx = (at(x + 1, y).height - at(x - 1, y).height) * 0.5f * relief;
            const float dy = (at(x, y + 1).height - at(x, y - 1).height) * 0.5f * relief;
            const float inv = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
            const size_t i = (size_t(y) * kSize + size_t(x)) * 4;
            albedo[i] = byte(std::sqrt(t.r)); albedo[i + 1] = byte(std::sqrt(t.g)); albedo[i + 2] = byte(std::sqrt(t.b)); albedo[i + 3] = byte(t.metal);
            normal[i] = byte(-dx * inv * 0.5f + 0.5f); normal[i + 1] = byte(-dy * inv * 0.5f + 0.5f); normal[i + 2] = byte(t.rough); normal[i + 3] = byte(t.ao);
        }
    });
}

// Distance from a point to a segment.
float segment(float px, float py, float ax, float ay, float bx, float by) {
    const float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    const float t = std::clamp((wx * vx + wy * vy) / (vx * vx + vy * vy + 1e-9f), 0.0f, 1.0f);
    return std::hypot(wx - vx * t, wy - vy * t);
}

// One sign's plate: the strokes of the sign cut as V-shaped grooves, inside a thin cut frame.
void sign(int symbol, std::vector<uint8_t>& out) {
    const std::vector<GlyphStroke> strokes = gateGlyph(symbol);
    std::vector<float> height(size_t(kSignW) * kSignH), cut(size_t(kSignW) * kSignH);
    const float cx = kSignW * 0.5f, cy = kSignH * 0.5f, pitch = 66.0f, half = 11.0f;
    for (int y = 0; y < kSignH; ++y)
        for (int x = 0; x < kSignW; ++x) {
            const float px = float(x) + 0.5f, py = float(y) + 0.5f;
            float d = 1e9f;
            for (const GlyphStroke& s : strokes) {
                // Points 0..8 of the grid, row by row from the top; v grows upwards in the texture.
                const float ax = cx + float(s.from % 3 - 1) * pitch, ay = cy + float(1 - s.from / 3) * pitch;
                const float bx = cx + float(s.to % 3 - 1) * pitch, by = cy + float(1 - s.to / 3) * pitch;
                d = std::min(d, segment(px, py, ax, ay, bx, by));
            }
            const float groove = 1.0f - smooth(0.0f, half, d);
            // Frame: a rounded rectangle 16 pixels inside the plate.
            const float qx = std::fabs(px - cx) - (kSignW * 0.5f - 44.0f), qy = std::fabs(py - cy) - (kSignH * 0.5f - 44.0f);
            const float box = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - 28.0f;
            const float frame = 1.0f - smooth(0.0f, 5.0f, std::fabs(box));
            height[size_t(y) * kSignW + size_t(x)] = 1.0f - std::max(groove, 0.55f * frame);
            cut[size_t(y) * kSignW + size_t(x)] = groove;
        }
    out.resize(size_t(kSignW) * kSignH * 4);
    for (int y = 0; y < kSignH; ++y)
        for (int x = 0; x < kSignW; ++x) {
            auto at = [&](int ax, int ay) { return height[size_t(std::clamp(ay, 0, kSignH - 1)) * kSignW + size_t(std::clamp(ax, 0, kSignW - 1))]; };
            // The grooves are about as deep as they are wide: 11 texels.
            const float dx = (at(x + 1, y) - at(x - 1, y)) * 0.5f * 11.0f, dy = (at(x, y + 1) - at(x, y - 1)) * 0.5f * 11.0f;
            const float inv = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
            const size_t i = (size_t(y) * kSignW + size_t(x)) * 4;
            out[i] = byte(-dx * inv * 0.5f + 0.5f); out[i + 1] = byte(-dy * inv * 0.5f + 0.5f);
            out[i + 2] = byte(at(x, y)); out[i + 3] = byte(cut[size_t(y) * kSignW + size_t(x)]);
        }
}

void finishArray(bool repeat) {
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    float most = 1.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &most);
    glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY, std::min(most, 16.0f));
}

// The two materials of the gate, colour and normal of each layer, and the plates of the signs.
struct GateMaterials {
    std::vector<uint8_t> albedo[2], normal[2];
    std::vector<std::vector<uint8_t>> signs;
};

// The materials take seconds to make: they are kept in the cache on disk, under a key that holds the
// version of the code below and some values of the material functions. The signs are quick to make.
GateMaterials readOrMakeMaterials() {
    GateMaterials out;
    out.signs.resize(kGateSymbols);
    rows(kGateSymbols, [&](int symbol) { sign(symbol, out.signs[size_t(symbol)]); });
    constexpr uint64_t kCodeVersion = 1;
    CacheKey key("gate materials");
    key.add(kCodeVersion).add(uint64_t(kSize)).add(26.0).add(34.0);
    for (int i = 0; i < 61; ++i) {
        const float u = float((i * 37) % 61) / 61.0f + 0.003f, v = float((i * 11) % 61) / 61.0f + 0.007f;
        const Texel a = alloy(u, v), b = stone(u, v);
        key.add(&a, sizeof a).add(&b, sizeof b);
    }
    std::vector<std::vector<uint8_t>> cached;
    const size_t bytes = size_t(kSize) * kSize * 4;
    if (readCacheEntry("gate-materials.bin", key.value(), cached) && cached.size() == 4 && cached[0].size() == bytes && cached[1].size() == bytes &&
        cached[2].size() == bytes && cached[3].size() == bytes) {
        out.albedo[0] = std::move(cached[0]); out.albedo[1] = std::move(cached[1]);
        out.normal[0] = std::move(cached[2]); out.normal[1] = std::move(cached[3]);
        return out;
    }
    material(alloy, 26.0f, out.albedo[kGateAlloyLayer], out.normal[kGateAlloyLayer]);
    material(stone, 34.0f, out.albedo[kGateStoneLayer], out.normal[kGateStoneLayer]);
    writeCacheEntry("gate-materials.bin", key.value(), {out.albedo[0], out.albedo[1], out.normal[0], out.normal[1]});
    return out;
}

// Read or made in the background from the moment the program starts, as the ground materials are.
std::future<GateMaterials>& pendingMaterials() {
    static std::future<GateMaterials> pending = std::async(std::launch::async, [] {
        addCacheReadDirectory(shippedCacheDirectory(findAssetsDirectory("")));
        return readOrMakeMaterials();
    });
    return pending;
}
const struct Starter {
    Starter() { pendingMaterials(); }
} starter;

}  // namespace

GateTextures makeGateTextures() {
    GateTextures t;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    const GateMaterials made = pendingMaterials().valid() ? pendingMaterials().get() : readOrMakeMaterials();
    const std::vector<uint8_t>* albedo = made.albedo;
    const std::vector<uint8_t>* normal = made.normal;
    for (int pass = 0; pass < 2; ++pass) {
        GLuint& tex = pass == 0 ? t.albedo : t.normal;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
        glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kSize, kSize, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        for (int layer = 0; layer < 2; ++layer)
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, kSize, kSize, 1, GL_RGBA, GL_UNSIGNED_BYTE, (pass == 0 ? albedo : normal)[layer].data());
        finishArray(true);
    }

    const std::vector<std::vector<uint8_t>>& plates = made.signs;
    glGenTextures(1, &t.signs);
    glBindTexture(GL_TEXTURE_2D_ARRAY, t.signs);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, kSignW, kSignH, kGateSymbols, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    for (int symbol = 0; symbol < kGateSymbols; ++symbol)
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, symbol, kSignW, kSignH, 1, GL_RGBA, GL_UNSIGNED_BYTE, plates[size_t(symbol)].data());
    finishArray(false);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    return t;
}

}  // namespace wx
