#include "render/environment.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#include "core/paths.h"

namespace wx {
namespace {

float halfToFloat(uint16_t h) {
    const uint32_t sign = uint32_t(h >> 15) << 31, exponent = (h >> 10) & 0x1f, mantissa = h & 0x3ff;
    uint32_t bits;
    if (exponent == 0) {
        if (mantissa == 0) bits = sign;
        else {
            float f = std::ldexp(float(mantissa), -24);
            return sign ? -f : f;
        }
    } else if (exponent == 31) {
        bits = sign | 0x7f800000u | (mantissa << 13);
    } else {
        bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
    }
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

// What the shaders read, in std140 layout.
struct Block {
    float rot[3][4];      // rows of the turn from the site's axes to the picture's
    float sh[9][4];
    float params[4];      // strength, 1 / brightness of the upper half, last mip level, night
};

}  // namespace

Environment::Environment(const std::string& assetsDirectory) {
    glGenBuffers(1, &block_);
    glBindBuffer(GL_UNIFORM_BUFFER, block_);
    Block zero{};
    glBufferData(GL_UNIFORM_BUFFER, sizeof zero, &zero, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, kEnvironmentBlockBinding, block_);
    glGenTextures(1, &blank_);
    glBindTexture(GL_TEXTURE_2D, blank_);
    const float black[3] = {0, 0, 0};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB16F, 1, 1, 0, GL_RGB, GL_FLOAT, black);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (assetsDirectory.empty()) return;
    if (load(assetsDirectory + "/sky/day.sky", sky_[0])) {
        if (!load(assetsDirectory + "/sky/night.sky", sky_[1])) sky_[1] = sky_[0], sky_[1].texture = 0;
        std::fprintf(stderr, "lighting: photographed sky from %s/sky\n", assetsDirectory.c_str());
    }
}

Environment::~Environment() {
    for (Sky& s : sky_)
        if (s.texture) glDeleteTextures(1, &s.texture);
    glDeleteTextures(1, &blank_);
    glDeleteBuffers(1, &block_);
}

bool Environment::load(const std::string& path, Sky& sky) {
    std::ifstream in(fsPath(path), std::ios::binary);
    if (!in) return false;
    std::string magic, size, sun;
    if (!std::getline(in, magic) || magic != "WXSKY1" || !std::getline(in, size) || !std::getline(in, sun)) return false;
    int w = 0, h = 0;
    double sx = 0, sy = 0, sz = 0;
    if (std::sscanf(size.c_str(), "%d %d", &w, &h) != 2 || std::sscanf(sun.c_str(), "%lf %lf %lf", &sx, &sy, &sz) != 3) return false;
    if (w < 8 || h < 4 || w > 8192 || h > 4096) return false;
    std::vector<uint16_t> half(size_t(w) * size_t(h) * 3);
    if (!in.read(reinterpret_cast<char*>(half.data()), std::streamsize(half.size() * 2))) return false;

    // The light round each direction, projected on the first nine spherical harmonics and convolved
    // with a cosine (Ramamoorthi and Hanrahan), divided by pi so that it reads like a radiance.
    double L[9][3] = {};
    double upper = 0.0, upperWeight = 0.0;
    const double pi = 3.14159265358979;
    for (int y = 0; y < h; ++y) {
        const double theta = pi * (y + 0.5) / h, st = std::sin(theta), ct = std::cos(theta);
        const double dOmega = (2.0 * pi / w) * (pi / h) * st;
        for (int x = 0; x < w; ++x) {
            const double phi = 2.0 * pi * (x + 0.5) / w;
            const double dx = st * std::cos(phi), dy = ct, dz = st * std::sin(phi);
            const double basis[9] = {1.0, dy, dz, dx, dx * dy, dy * dz, 3.0 * dz * dz - 1.0, dx * dz, dx * dx - dy * dy};
            const size_t i = (size_t(y) * size_t(w) + size_t(x)) * 3;
            const double c[3] = {halfToFloat(half[i]), halfToFloat(half[i + 1]), halfToFloat(half[i + 2])};
            for (int k = 0; k < 9; ++k)
                for (int j = 0; j < 3; ++j) L[k][j] += c[j] * basis[k] * dOmega;
            if (dy > 0.0) {
                upper += (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]) * dOmega;
                upperWeight += dOmega;
            }
        }
    }
    // Squared normalisation of each basis function, times the cosine lobe's band factor, over pi.
    const double norm[9] = {0.282095 * 0.282095, 0.488603 * 0.488603, 0.488603 * 0.488603, 0.488603 * 0.488603,
                            1.092548 * 1.092548, 1.092548 * 1.092548, 0.315392 * 0.315392, 1.092548 * 1.092548, 0.546274 * 0.546274};
    const double band[9] = {pi, 2.0 * pi / 3.0, 2.0 * pi / 3.0, 2.0 * pi / 3.0, pi / 4.0, pi / 4.0, pi / 4.0, pi / 4.0, pi / 4.0};
    for (int k = 0; k < 9; ++k)
        for (int j = 0; j < 3; ++j) sky.sh[k][j] = float(L[k][j] * norm[k] * band[k] / pi);
    sky.upperLuma = float(std::max(upper / std::max(upperWeight, 1e-9), 1e-6));
    sky.sunAzimuth = std::atan2(sz, sx);

    glGenTextures(1, &sky.texture);
    glBindTexture(GL_TEXTURE_2D, sky.texture);
    sky.levels = 1 + int(std::floor(std::log2(double(std::max(w, h)))));
    glTexStorage2D(GL_TEXTURE_2D, sky.levels, GL_RGB16F, w, h);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGB, GL_HALF_FLOAT, half.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return true;
}

void Environment::bind(const dvec3& sunSite, double night, double strength) {
    const Sky& sky = sky_[night > 0.5 && sky_[1].texture ? 1 : 0];
    Block b{};
    // Turned about the vertical so that the picture's sun has the azimuth of the world's.
    const double turn = sky.sunAzimuth - std::atan2(sunSite.z, sunSite.x);
    const double c = std::cos(turn), s = std::sin(turn);
    const float rot[3][3] = {{float(c), 0.0f, float(-s)}, {0.0f, 1.0f, 0.0f}, {float(s), 0.0f, float(c)}};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) b.rot[r][k] = rot[r][k];
    for (int k = 0; k < 9; ++k)
        for (int j = 0; j < 3; ++j) b.sh[k][j] = sky.sh[k][j];
    b.params[0] = sky.texture ? float(std::clamp(strength, 0.0, 1.0)) : 0.0f;
    b.params[1] = 1.0f / sky.upperLuma;
    b.params[2] = float(sky.levels - 1);
    b.params[3] = float(night);
    glBindBuffer(GL_UNIFORM_BUFFER, block_);
    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof b, &b);
    glBindBufferBase(GL_UNIFORM_BUFFER, kEnvironmentBlockBinding, block_);
    glActiveTexture(GL_TEXTURE0 + kEnvironmentTextureUnit);
    glBindTexture(GL_TEXTURE_2D, sky.texture ? sky.texture : blank_);
    glActiveTexture(GL_TEXTURE0);
}

}  // namespace wx
