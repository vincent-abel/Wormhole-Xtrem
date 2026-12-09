#include "render/texture_synth.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#include "core/disk_cache.h"
#include "core/hash.h"
#include "core/math.h"

namespace wx {

namespace {

float unit(uint64_t h) { return float(h >> 40) * (1.0f / 16777216.0f); }
float quintic(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

// ---- Block compression (S3TC DXT5 and RGTC2) ---------------------------------------------------

// One 4x4 block of a single channel: two end values and sixteen 3-bit steps between them.
void packAlphaBlock(const uint8_t* values, uint8_t* out) {
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) { lo = std::min(lo, int(values[i])); hi = std::max(hi, int(values[i])); }
    out[0] = uint8_t(hi);
    out[1] = uint8_t(lo);
    uint64_t bits = 0;
    if (hi > lo) {
        // Steps in the file's order: 0 = hi, 1 = lo, 2..7 = from hi down to lo.
        static const int order[8] = {1, 7, 6, 5, 4, 3, 2, 0};
        for (int i = 0; i < 16; ++i) {
            int step = ((int(values[i]) - lo) * 7 * 2 + (hi - lo)) / ((hi - lo) * 2);   // 0 (lo) .. 7 (hi)
            bits |= uint64_t(order[step]) << (3 * i);
        }
    }
    for (int i = 0; i < 6; ++i) out[2 + i] = uint8_t(bits >> (8 * i));
}

// One 4x4 block of colour: two 5:6:5 end colours along the block's main direction, and sixteen 2-bit steps.
void packColorBlock(const uint8_t* rgba, uint8_t* out) {
    float mean[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 3; ++c) mean[c] += rgba[i * 4 + c];
    for (float& m : mean) m /= 16.0f;
    // Main direction: the diagonal of the bounding box, each axis signed by how it varies with the others.
    float cov[3] = {0, 0, 0}, lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        const float d[3] = {rgba[i * 4] - mean[0], rgba[i * 4 + 1] - mean[1], rgba[i * 4 + 2] - mean[2]};
        cov[0] += d[0] * d[1];
        cov[1] += d[1] * d[2];
        for (int c = 0; c < 3; ++c) { lo[c] = std::min(lo[c], float(rgba[i * 4 + c])); hi[c] = std::max(hi[c], float(rgba[i * 4 + c])); }
    }
    float a[3] = {hi[0], hi[1], hi[2]}, b[3] = {lo[0], lo[1], lo[2]};
    if (cov[0] < 0) std::swap(a[0], b[0]);
    if (cov[1] < 0) std::swap(a[2], b[2]);
    auto to565 = [](const float* c) {
        return uint16_t((int(c[0] * 31.0f / 255.0f + 0.5f) << 11) | (int(c[1] * 63.0f / 255.0f + 0.5f) << 5) | int(c[2] * 31.0f / 255.0f + 0.5f));
    };
    uint16_t c0 = to565(a), c1 = to565(b);
    if (c0 < c1) { std::swap(c0, c1); std::swap(a, b); }
    uint32_t bits = 0;
    if (c0 != c1) {
        float dir[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
        float len2 = dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2];
        // Steps in the file's order: 0 = c0, 1 = c1, 2 = two thirds c0, 3 = one third c0.
        static const uint32_t order[4] = {1, 3, 2, 0};
        for (int i = 0; i < 16; ++i) {
            float t = ((rgba[i * 4] - b[0]) * dir[0] + (rgba[i * 4 + 1] - b[1]) * dir[1] + (rgba[i * 4 + 2] - b[2]) * dir[2]) / len2;
            int step = std::clamp(int(t * 3.0f + 0.5f), 0, 3);
            bits |= order[step] << (2 * i);
        }
    }
    out[0] = uint8_t(c0); out[1] = uint8_t(c0 >> 8);
    out[2] = uint8_t(c1); out[3] = uint8_t(c1 >> 8);
    for (int i = 0; i < 4; ++i) out[4 + i] = uint8_t(bits >> (8 * i));
}

// Compresses an RGBA image (side a multiple of 4): as DXT5 (colour and alpha), or as RGTC2 (R and G only).
std::vector<uint8_t> compress(const std::vector<uint8_t>& rgba, int size, bool twoChannels) {
    std::vector<uint8_t> out(size_t(size / 4) * size_t(size / 4) * 16);
    uint8_t* dst = out.data();
    for (int by = 0; by < size; by += 4)
        for (int bx = 0; bx < size; bx += 4, dst += 16) {
            uint8_t block[64], first[16], second[16];
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const uint8_t* p = &rgba[(size_t(by + y) * size_t(size) + size_t(bx + x)) * 4];
                    for (int c = 0; c < 4; ++c) block[(y * 4 + x) * 4 + c] = p[c];
                    first[y * 4 + x] = twoChannels ? p[0] : p[3];
                    second[y * 4 + x] = p[1];
                }
            packAlphaBlock(first, dst);
            if (twoChannels) packAlphaBlock(second, dst + 8);
            else packColorBlock(block, dst + 8);
        }
    return out;
}

std::vector<uint8_t> halve(const std::vector<uint8_t>& rgba, int size) {
    const int half = size / 2;
    std::vector<uint8_t> out(size_t(half) * size_t(half) * 4);
    for (int y = 0; y < half; ++y)
        for (int x = 0; x < half; ++x)
            for (int c = 0; c < 4; ++c) {
                const size_t i = (size_t(2 * y) * size_t(size) + size_t(2 * x)) * 4 + size_t(c);
                out[(size_t(y) * size_t(half) + size_t(x)) * 4 + size_t(c)] =
                    uint8_t((int(rgba[i]) + rgba[i + 4] + rgba[i + size_t(size) * 4] + rgba[i + size_t(size) * 4 + 4] + 2) / 4);
            }
    return out;
}

// Linear light to an sRGB byte, through a table of 4096 steps.
uint8_t toSrgb(float linear) {
    static const std::vector<uint8_t> table = [] {
        std::vector<uint8_t> t(4097);
        for (int i = 0; i <= 4096; ++i) {
            const float l = float(i) / 4096.0f;
            const float s = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
            t[size_t(i)] = uint8_t(s * 255.0f + 0.5f);
        }
        return t;
    }();
    return table[size_t(std::clamp(linear, 0.0f, 1.0f) * 4096.0f + 0.5f)];
}

// Every mip level of one layer, compressed.
struct LayerData {
    std::vector<std::vector<uint8_t>> albedo, normal;
    MaterialInfo info;
};

// Compresses the mip levels of a layer from its full-size pictures.
void compressLevels(std::vector<uint8_t> albedo, std::vector<uint8_t> normal, int size, LayerData& out) {
    for (int level = size; level >= 4; level /= 2) {
        out.albedo.push_back(compress(albedo, level, false));
        out.normal.push_back(compress(normal, level, true));
        if (level > 4) { albedo = halve(albedo, level); normal = halve(normal, level); }
    }
}

float fromSrgb(uint8_t s) {
    static const std::vector<float> table = [] {
        std::vector<float> t(256);
        for (int i = 0; i < 256; ++i) {
            const float v = float(i) / 255.0f;
            t[size_t(i)] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table[s];
}

// A layer from pictures: brought to the size of the layer (repeated if smaller, halved if larger), the
// ambient occlusion folded into the colour, the normal kept in red and green.
LayerData pictureLayer(MaterialPictures& pictures, int size) {
    LayerData out;
    while (pictures.size > size) {
        pictures.albedo = halve(pictures.albedo, pictures.size);
        pictures.normal = halve(pictures.normal, pictures.size);
        pictures.size /= 2;
    }
    const int from = pictures.size, repeats = size / from;
    const size_t count = size_t(size) * size_t(size);
    std::vector<uint8_t> albedo(count * 4), normal(count * 4);
    double sum = 0;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const size_t i = size_t(y) * size_t(size) + size_t(x), j = size_t(y % from) * size_t(from) + size_t(x % from);
            const uint8_t* a = &pictures.albedo[j * 4];
            const uint8_t* n = &pictures.normal[j * 4];
            // Occlusion darkens the colour, a little less than it would the light.
            const float ao = 0.25f + 0.75f * float(n[2]) / 255.0f;
            float lum = 0;
            for (int c = 0; c < 3; ++c) {
                const float linear = fromSrgb(a[c]) * ao;
                albedo[i * 4 + size_t(c)] = toSrgb(linear);
                lum += linear * (c == 0 ? 0.2126f : (c == 1 ? 0.7152f : 0.0722f));
            }
            sum += lum;
            albedo[i * 4 + 3] = a[3];
            normal[i * 4 + 0] = n[0];
            normal[i * 4 + 1] = n[1];
            normal[i * 4 + 2] = 255;
            normal[i * 4 + 3] = 255;
        }
    pictures = {};
    compressLevels(std::move(albedo), std::move(normal), size, out);
    out.info = {true, true, repeats, float(sum / double(count))};
    return out;
}

// The version of the code that turns a material into its layer: raise it whenever that code changes
// (the compression, the mip levels, the folding of the occlusion, the hollows), so the entries of the
// cache made by the old code are refused. The material functions themselves need not: the key holds
// some of their values.
constexpr uint64_t kLayerCodeVersion = 1;

// What the layer of a material depends on: its settings, the files of its pictures, and the values of
// its function at a few points (so a change to the function makes another key).
uint64_t layerKey(const MaterialSpec& spec, int size) {
    CacheKey key("material layer");
    key.add(kLayerCodeVersion).add(uint64_t(size)).add(double(spec.relief)).add(double(spec.cavity)).add(spec.cacheName);
    for (const std::string& file : spec.sources) key.addFile(file);
    if (spec.make) {
        const std::function<Texel(float, float)> material = spec.make();
        for (int i = 0; i < 61; ++i) {
            const float u = float((i * 37) % 61) / 61.0f + 0.003f, v = float((i * 11) % 61) / 61.0f + 0.007f;
            const Texel t = material(u, v);
            key.add(&t, sizeof t);
        }
    }
    return key.value();
}

// A layer as the blobs of a cache entry: what became of it, then the mip levels of its colour and of its normal.
std::vector<std::vector<uint8_t>> layerBlobs(const LayerData& layer) {
    std::vector<std::vector<uint8_t>> blobs(1, std::vector<uint8_t>(sizeof(MaterialInfo)));
    std::memcpy(blobs[0].data(), &layer.info, sizeof(MaterialInfo));
    blobs.insert(blobs.end(), layer.albedo.begin(), layer.albedo.end());
    blobs.insert(blobs.end(), layer.normal.begin(), layer.normal.end());
    return blobs;
}
bool layerFromBlobs(std::vector<std::vector<uint8_t>>& blobs, int size, LayerData& out) {
    int levels = 0;
    for (int level = size; level >= 4; level /= 2) ++levels;
    if (blobs.size() != size_t(1 + 2 * levels) || blobs[0].size() != sizeof(MaterialInfo)) return false;
    int side = size;
    for (int level = 0; level < levels; ++level, side /= 2) {
        const size_t bytes = size_t(side / 4) * size_t(side / 4) * 16;
        if (blobs[size_t(1 + level)].size() != bytes || blobs[size_t(1 + levels + level)].size() != bytes) return false;
    }
    std::memcpy(&out.info, blobs[0].data(), sizeof(MaterialInfo));
    if (!out.info.made) return false;
    out.albedo.assign(std::make_move_iterator(blobs.begin() + 1), std::make_move_iterator(blobs.begin() + 1 + levels));
    out.normal.assign(std::make_move_iterator(blobs.begin() + 1 + levels), std::make_move_iterator(blobs.end()));
    return true;
}

LayerData makeLayer(const MaterialSpec& spec, int size, const std::atomic<bool>& cancel);

// A layer read from the cache on disk, or made and then written to it.
LayerData buildLayer(const MaterialSpec& spec, int size, const std::atomic<bool>& cancel) {
    if (spec.cacheName.empty()) return makeLayer(spec, size, cancel);
    const uint64_t key = layerKey(spec, size);
    const std::string name = "materials/" + spec.cacheName + "-" + std::to_string(size) + ".bin";
    std::vector<std::vector<uint8_t>> blobs;
    LayerData out;
    if (readCacheEntry(name, key, blobs) && layerFromBlobs(blobs, size, out)) return out;
    out = makeLayer(spec, size, cancel);
    if (out.info.made && !cancel) writeCacheEntry(name, key, layerBlobs(out));
    return out;
}

LayerData makeLayer(const MaterialSpec& spec, int size, const std::atomic<bool>& cancel) {
    if (spec.load) {
        MaterialPictures pictures;
        if (spec.load(pictures) && pictures.size >= 4 && (pictures.size & (pictures.size - 1)) == 0 && (pictures.size > size || size % pictures.size == 0) &&
            pictures.albedo.size() == size_t(pictures.size) * size_t(pictures.size) * 4 && pictures.normal.size() == pictures.albedo.size())
            return pictureLayer(pictures, size);
    }
    if (!spec.make) return {};
    const std::function<Texel(float, float)> material = spec.make();
    const size_t count = size_t(size) * size_t(size);
    std::vector<Texel> texels(count);
    std::vector<float> height(count);
    for (int y = 0; y < size; ++y) {
        if (cancel) return {};
        for (int x = 0; x < size; ++x) {
            const size_t i = size_t(y) * size_t(size) + size_t(x);
            texels[i] = material((float(x) + 0.5f) / float(size), (float(y) + 0.5f) / float(size));
            height[i] = std::clamp(texels[i].height, 0.0f, 1.0f);
        }
    }
    // The hollows: where the ground is lower than its surroundings (a blur over about 17 texels,
    // first along the rows, then along the columns; the texture repeats, so both wrap round).
    std::vector<float> blur(count), pass(count), line(size_t(size) + 32);
    const int reach = 8;
    const float share = 1.0f / float(2 * reach + 1);
    auto smear = [&](const float* from, size_t stride, float* to) {
        // `line` holds the values with `reach` + 1 more on each side, copied from the other end.
        for (int k = 0; k < size + 2 * reach + 2; ++k) line[size_t(k)] = from[size_t((k - reach - 1 + size) % size) * stride];
        float sum = 0;
        for (int k = 1; k <= 2 * reach + 1; ++k) sum += line[size_t(k)];
        for (int x = 0; x < size; ++x) {
            to[size_t(x) * stride] = sum * share;
            sum += line[size_t(x + 2 * reach + 2)] - line[size_t(x + 1)];
        }
    };
    for (int y = 0; y < size; ++y) smear(&height[size_t(y) * size_t(size)], 1, &pass[size_t(y) * size_t(size)]);
    for (int x = 0; x < size; ++x) smear(&pass[size_t(x)], size_t(size), &blur[size_t(x)]);
    std::vector<uint8_t> albedo(count * 4), normal(count * 4);
    const float slope = spec.relief * float(size) / 1024.0f * 8.0f;
    for (int y = 0; y < size; ++y) {
        const float* up = &height[size_t(y == 0 ? size - 1 : y - 1) * size_t(size)];
        const float* down = &height[size_t(y == size - 1 ? 0 : y + 1) * size_t(size)];
        const float* row = &height[size_t(y) * size_t(size)];
        for (int x = 0; x < size; ++x) {
            const size_t i = size_t(y) * size_t(size) + size_t(x);
            const float shade = 1.0f - spec.cavity * std::clamp((blur[i] - height[i]) * 6.0f, 0.0f, 1.0f);
            albedo[i * 4 + 0] = toSrgb(texels[i].r * shade);
            albedo[i * 4 + 1] = toSrgb(texels[i].g * shade);
            albedo[i * 4 + 2] = toSrgb(texels[i].b * shade);
            albedo[i * 4 + 3] = uint8_t(height[i] * 255.0f + 0.5f);
            const float dx = (row[x == size - 1 ? 0 : x + 1] - row[x == 0 ? size - 1 : x - 1]) * slope, dy = (down[x] - up[x]) * slope;
            const float inv = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
            normal[i * 4 + 0] = uint8_t((-dx * inv * 0.5f + 0.5f) * 255.0f + 0.5f);
            normal[i * 4 + 1] = uint8_t((-dy * inv * 0.5f + 0.5f) * 255.0f + 0.5f);
            normal[i * 4 + 2] = 255;
            normal[i * 4 + 3] = 255;
        }
    }
    LayerData out;
    double sum = 0;
    for (const Texel& t : texels) sum += 0.2126f * t.r + 0.7152f * t.g + 0.0722f * t.b;
    compressLevels(std::move(albedo), std::move(normal), size, out);
    out.info = {true, false, 1, float(sum / double(count))};
    return out;
}

GLuint uploadArray(const std::vector<const LayerData*>& layers, int size, bool normal) {
    const size_t layerCount = layers.size();
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
    const GLenum format = normal ? GL_COMPRESSED_RG_RGTC2 : GL_COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT;
    int levels = 0;
    for (int level = size; level >= 4; level /= 2) ++levels;
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, levels, format, size, size, GLsizei(layerCount));
    for (size_t layer = 0; layer < layerCount; ++layer) {
        int side = size;
        for (int level = 0; level < levels; ++level, side /= 2) {
            if (layers[layer]->albedo.empty()) continue;      // never made: left undefined (a shader never picks it)
            const std::vector<uint8_t>& data = normal ? layers[layer]->normal[size_t(level)] : layers[layer]->albedo[size_t(level)];
            glCompressedTexSubImage3D(GL_TEXTURE_2D_ARRAY, level, 0, 0, GLint(layer), side, side, 1, format, GLsizei(data.size()), data.data());
        }
    }
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameterf(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_ANISOTROPY, 16.0f);
    return texture;
}

}  // namespace

Lattice::Lattice(uint64_t seed, int period) : p_(period), v_(size_t(period) * size_t(period)) {
    for (int y = 0; y < period; ++y)
        for (int x = 0; x < period; ++x) v_[size_t(y) * size_t(period) + size_t(x)] = unit(hashCombine(seed, uint64_t(period), uint64_t(x), uint64_t(y)));
}

float Lattice::at(float u, float v) const {
    const float x = u * float(p_), y = v * float(p_);
    int ix = int(x), iy = int(y);
    if (x < float(ix)) --ix;
    if (y < float(iy)) --iy;
    const float tx = quintic(x - float(ix)), ty = quintic(y - float(iy));
    // Nearly every point lies inside the unit square: the division of wrap() is kept for the others.
    const int x0 = unsigned(ix) < unsigned(p_) ? ix : wrap(ix), y0 = unsigned(iy) < unsigned(p_) ? iy : wrap(iy);
    const int x1 = x0 + 1 == p_ ? 0 : x0 + 1, y1 = y0 + 1 == p_ ? 0 : y0 + 1;
    const float* r0 = &v_[size_t(y0) * size_t(p_)];
    const float* r1 = &v_[size_t(y1) * size_t(p_)];
    const float a = r0[x0] + (r0[x1] - r0[x0]) * tx, b = r1[x0] + (r1[x1] - r1[x0]) * tx;
    return a + (b - a) * ty;
}

Fbm::Fbm(uint64_t seed, int period, int octaves, float gain) : gain_(gain), norm_(0) {
    float amp = 1;
    for (int i = 0; i < octaves; ++i) {
        octaves_.emplace_back(seed + uint64_t(i) * 131, period << i);
        norm_ += amp;
        amp *= gain;
    }
}

float Fbm::at(float u, float v) const {
    float sum = 0, amp = 1;
    for (const Lattice& o : octaves_) {
        sum += amp * o.at(u, v);
        amp *= gain_;
    }
    return sum / norm_;
}

Cells::Cells(uint64_t seed, int period) : p_(period), px_(size_t(period) * size_t(period)), py_(px_.size()), id_(px_.size()) {
    for (int y = 0; y < period; ++y)
        for (int x = 0; x < period; ++x) {
            const size_t i = size_t(y) * size_t(period) + size_t(x);
            px_[i] = unit(hashCombine(seed, uint64_t(x), uint64_t(y), 1));
            py_[i] = unit(hashCombine(seed, uint64_t(x), uint64_t(y), 2));
            id_[i] = unit(hashCombine(seed, uint64_t(x), uint64_t(y), 3));
        }
}

void Cells::at(float u, float v, float& f1, float& f2, float* id) const {
    const float x = (u - std::floor(u)) * float(p_), y = (v - std::floor(v)) * float(p_);
    const int ix = std::min(int(x), p_ - 1), iy = std::min(int(y), p_ - 1);
    float best = 81.0f, second = 81.0f;
    size_t nearest = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        int cy = iy + dy;
        const int wy = cy < 0 ? cy + p_ : (cy >= p_ ? cy - p_ : cy);
        for (int dx = -1; dx <= 1; ++dx) {
            const int cx = ix + dx;
            const int wx = cx < 0 ? cx + p_ : (cx >= p_ ? cx - p_ : cx);
            const size_t i = size_t(wy) * size_t(p_) + size_t(wx);
            const float ex = float(cx) + px_[i] - x, ey = float(cy) + py_[i] - y;
            const float d = ex * ex + ey * ey;
            if (d < best) { second = best; best = d; nearest = i; }
            else if (d < second) second = d;
        }
    }
    f1 = std::sqrt(best);
    f2 = std::sqrt(second);
    if (id) *id = id_[nearest];
}

struct MaterialSynthesis::State {
    std::vector<MaterialSpec> specs;
    int size = 0;
    std::vector<LayerData> layers;
    std::unique_ptr<std::atomic<bool>[]> done;
    std::mutex mutex;
    std::condition_variable finished;
    std::atomic<size_t> next{0};
    std::atomic<bool> cancel{false};
    std::vector<std::thread> workers;
    void join() {
        for (auto& w : workers)
            if (w.joinable()) w.join();
    }
    // Waits for one material only: the others go on in the background.
    void wait(size_t material) {
        std::unique_lock<std::mutex> lock(mutex);
        finished.wait(lock, [&] { return done[material].load(); });
    }
};

MaterialSynthesis::MaterialSynthesis(std::vector<MaterialSpec> specs, int size) : state_(new State) {
    State* st = state_;
    st->specs = std::move(specs);
    st->size = size;
    st->layers.resize(st->specs.size());
    st->done = std::make_unique<std::atomic<bool>[]>(st->specs.size());
    for (size_t i = 0; i < st->specs.size(); ++i) st->done[i] = false;
    const unsigned threads = std::max(1u, std::min(unsigned(st->specs.size()), std::thread::hardware_concurrency()));
    for (unsigned t = 0; t < threads; ++t)
        st->workers.emplace_back([st] {
            for (size_t i = st->next++; i < st->specs.size() && !st->cancel; i = st->next++) {
                st->layers[i] = buildLayer(st->specs[i], st->size, st->cancel);
                {
                    std::lock_guard<std::mutex> lock(st->mutex);
                    st->done[i] = true;
                }
                st->finished.notify_all();
            }
        });
}

MaterialSynthesis::~MaterialSynthesis() {
    state_->cancel = true;
    state_->join();
    delete state_;
}

MaterialArray MaterialSynthesis::upload(size_t first, size_t count) {
    std::vector<size_t> materials(count);
    for (size_t i = 0; i < count; ++i) materials[i] = first + i;
    return upload(materials);
}

MaterialArray MaterialSynthesis::upload(const std::vector<size_t>& materials) {
    for (size_t i : materials) state_->wait(i);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    std::vector<const LayerData*> layers;
    for (size_t i : materials) layers.push_back(&state_->layers[i]);
    MaterialArray out;
    out.albedo = uploadArray(layers, state_->size, false);
    out.normal = uploadArray(layers, state_->size, true);
    // The compressed data is on the graphics card now.
    for (size_t i : materials) {
        const MaterialInfo info = state_->layers[i].info;
        state_->layers[i] = {};
        state_->layers[i].info = info;
    }
    return out;
}

MaterialInfo MaterialSynthesis::info(size_t material) {
    state_->wait(material);
    return state_->layers[material].info;
}

}  // namespace wx
