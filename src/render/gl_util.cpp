#include "render/gl_util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

#include "core/disk_cache.h"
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

namespace {

// What the driver says it is: a program binary is only valid for the same driver on the same card.
uint64_t driverKey() {
    static const uint64_t key = [] {
        CacheKey k("driver");
        for (GLenum what : {GL_VENDOR, GL_RENDERER, GL_VERSION, GL_SHADING_LANGUAGE_VERSION}) {
            const GLubyte* s = glGetString(what);
            k.add(std::string(s ? reinterpret_cast<const char*>(s) : ""));
        }
        return k.value();
    }();
    return key;
}

// Whether the driver still takes binaries of this format: some drivers fail badly, rather than
// refuse, a binary of a format they no longer list (after an update, or one card for another).
bool formatAccepted(GLenum format) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &count);
    std::vector<GLint> formats(size_t(std::max(count, 0)));
    if (count > 0) glGetIntegerv(GL_PROGRAM_BINARY_FORMATS, formats.data());
    return std::find(formats.begin(), formats.end(), GLint(format)) != formats.end();
}

bool binariesSupported() {
    static const bool supported = [] {
        GLint formats = 0;
        glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &formats);
        if (formats <= 0 && !cacheDirectory().empty())
            std::fprintf(stderr, "programs: the driver offers no binary format, so they are linked again at each start\n");
        return formats > 0 && !cacheDirectory().empty();
    }();
    return supported;
}

// The file of a program in the cache: its name (only letters and digits kept), and a hash of its sources
// so two programs of the same name do not take each other's place.
std::string programEntry(const std::string& name, uint64_t sources) {
    std::string file;
    for (char c : name) file += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    char hex[17];
    std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(sources));
    return "programs/" + file + "-" + std::string(hex, 8) + ".bin";
}

}  // namespace

GLuint makeProgram(const std::string& name, const char* vertexSrc, const char* fragmentSrc) {
    // A program linked at an earlier start is read back from the cache on disk, as the driver gave it.
    const bool binaries = binariesSupported();
    uint64_t key = 0;
    std::string entry;
    if (binaries) {
        const uint64_t sources = CacheKey("program sources").add(std::string(vertexSrc)).add(std::string(fragmentSrc)).value();
        key = CacheKey("program").add(sources).add(driverKey()).value();
        entry = programEntry(name, sources);
        std::vector<std::vector<uint8_t>> blobs;
        const bool read = readCacheEntry(entry, key, blobs) && blobs.size() == 2 && blobs[0].size() == 4 && !blobs[1].empty();
        const GLenum format = read ? GLenum(blobs[0][0] | blobs[0][1] << 8 | blobs[0][2] << 16 | uint32_t(blobs[0][3]) << 24) : 0;
        if (read && formatAccepted(format)) {
            GLuint p = glCreateProgram();
            glProgramBinary(p, format, blobs[1].data(), GLsizei(blobs[1].size()));
            GLint ok = 0;
            glGetProgramiv(p, GL_LINK_STATUS, &ok);
            if (ok) return p;
            glDeleteProgram(p);      // refused (the driver changed): made again from the sources below
        }
    }
    GLuint vs = compile(name, GL_VERTEX_SHADER, vertexSrc);
    GLuint fs = compile(name, GL_FRAGMENT_SHADER, fragmentSrc);
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    if (binaries) glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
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
    if (binaries) {
        GLint length = 0;
        glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &length);
        if (length > 0) {
            std::vector<std::vector<uint8_t>> blobs = {std::vector<uint8_t>(4), std::vector<uint8_t>(size_t(length))};
            GLenum format = 0;
            GLsizei written = 0;
            glGetProgramBinary(p, length, &written, &format, blobs[1].data());
            blobs[1].resize(size_t(std::max(written, 0)));
            for (int i = 0; i < 4; ++i) blobs[0][size_t(i)] = uint8_t(uint32_t(format) >> (8 * i));
            if (!blobs[1].empty()) writeCacheEntry(entry, key, blobs);
        }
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
    // The same values for every texture made: computed once (each renderer makes its own texture).
    static const std::vector<uint8_t> data = [&] {
        std::vector<uint8_t> values(size_t(n) * n * n);
        for (int z = 0; z < n; ++z)
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x) {
                    double v = 0, amp = 0.5;
                    for (int period = 4; period <= 32; period *= 2) {
                        double s = double(period) / n;
                        v += amp * octave(period, x * s, y * s, z * s);
                        amp *= 0.5;
                    }
                    values[size_t((z * n + y) * n + x)] = uint8_t(clampd(v / 0.9375, 0.0, 1.0) * 255.0);
                }
        return values;
    }();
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
