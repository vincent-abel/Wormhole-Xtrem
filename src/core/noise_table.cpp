#include "core/noise_table.h"

#include <cmath>

#include "core/hash.h"

namespace wx {

const std::vector<uint8_t>& noiseTable() {
    // Three octaves of lattice noise whose periods divide the table size, so the table tiles.
    static const std::vector<uint8_t> data = [] {
        const int n = kNoiseTableSize;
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
    return data;
}

double noiseTableAt(const dvec3& p) {
    const std::vector<uint8_t>& t = noiseTable();
    const int n = kNoiseTableSize;
    // Texel centres are at (i + 0.5) / n.
    const double x = p.x * n - 0.5, y = p.y * n - 0.5, z = p.z * n - 0.5;
    const double fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
    const double tx = x - fx, ty = y - fy, tz = z - fz;
    auto wrap = [n](double v) { const long long k = (long long)v % n; return int(k < 0 ? k + n : k); };
    const int x0 = wrap(fx), y0 = wrap(fy), z0 = wrap(fz), x1 = (x0 + 1) % n, y1 = (y0 + 1) % n, z1 = (z0 + 1) % n;
    auto at = [&](int i, int j, int k) { return double(t[size_t((k * n + j) * n + i)]) / 255.0; };
    const double c00 = lerp(at(x0, y0, z0), at(x1, y0, z0), tx), c10 = lerp(at(x0, y1, z0), at(x1, y1, z0), tx);
    const double c01 = lerp(at(x0, y0, z1), at(x1, y0, z1), tx), c11 = lerp(at(x0, y1, z1), at(x1, y1, z1), tx);
    return lerp(lerp(c00, c10, ty), lerp(c01, c11, ty), tz);
}

}  // namespace wx
