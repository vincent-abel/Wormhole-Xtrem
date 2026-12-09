#include "render/gl_util.h"

#include <cmath>
#include <stdexcept>
#include <vector>

#include "core/hash.h"

namespace wx {

namespace {
GLuint compile(const std::string& name, GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        throw std::runtime_error("shader '" + name + "' (" + (type == GL_VERTEX_SHADER ? "vertex" : "fragment") +
                                 ") failed to compile:\n" + log);
    }
    return s;
}
}  // namespace

GLuint makeProgram(const std::string& name, const char* vertexSrc, const char* fragmentSrc) {
    GLuint vs = compile(name, GL_VERTEX_SHADER, vertexSrc);
    GLuint fs = compile(name, GL_FRAGMENT_SHADER, fragmentSrc);
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        throw std::runtime_error("program '" + name + "' failed to link:\n" + log);
    }
    return p;
}

GLuint makeNoiseTexture3D() {
    // Three octaves of lattice noise whose periods divide the texture size, so the texture tiles.
    const int n = 64;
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
    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_3D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, n, n, n, 0, GL_RED, GL_UNSIGNED_BYTE, data.data());
    glGenerateMipmap(GL_TEXTURE_3D);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_REPEAT);
    return tex;
}

}  // namespace wx
