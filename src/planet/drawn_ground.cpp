#include "planet/drawn_ground.h"

#include <algorithm>
#include <cmath>

namespace wx {

int cubePlace(const dvec3& d, double& u, double& v) {
    const double x = std::fabs(d.x), y = std::fabs(d.y), z = std::fabs(d.z);
    if (x >= y && x >= z) {
        u = (d.x > 0 ? -d.z : d.z) / x;
        v = d.y / x;
        return d.x > 0 ? 0 : 1;
    }
    if (y >= z) {
        u = d.x / y;
        v = (d.y > 0 ? -d.z : d.z) / y;
        return d.y > 0 ? 2 : 3;
    }
    u = (d.z > 0 ? d.x : -d.x) / z;
    v = d.y / z;
    return d.z > 0 ? 4 : 5;
}

namespace {
// The height of a quad's surface at (s, t) in it, from the heights of its corners: its two triangles
// meet along the diagonal from its corner (1, 0) to (0, 1).
template <typename Corner>
double inQuad(double s, double t, const Corner& corner) {
    const double h10 = corner(1, 0), h01 = corner(0, 1);
    if (s + t <= 1.0) {
        const double h00 = corner(0, 0);
        return h00 + (h10 - h00) * s + (h01 - h00) * t;
    }
    const double h11 = corner(1, 1);
    return h11 + (h01 - h11) * (1.0 - s) + (h10 - h11) * (1.0 - t);
}
}  // namespace

double meshHeight(const Terrain& terrain, int level, const dvec3& dir) {
    double u, v;
    const int face = cubePlace(dir, u, v);
    const int64_t n = int64_t(kChunkQuads) << level;
    const double a = (u + 1.0) * 0.5 * double(n), b = (v + 1.0) * 0.5 * double(n);
    const int64_t i = std::clamp(int64_t(a), int64_t(0), n - 1), j = std::clamp(int64_t(b), int64_t(0), n - 1);
    const int octaves = std::min(level + 5, kMaxOctaves);
    return inQuad(a - double(i), b - double(j), [&](int di, int dj) {
        return terrain.surfaceHeight(cubeDirection(face, -1.0 + 2.0 * double(i + di) / double(n), -1.0 + 2.0 * double(j + dj) / double(n)), octaves);
    });
}

DrawnGround::DrawnGround(const Terrain& terrain) : terrain_(terrain), first_(std::max(0, terrain.maxLevel() - kDrawnLevels)) {}

double DrawnGround::vertex(int level, int face, int64_t i, int64_t j) {
    const uint64_t key = uint64_t(level) << 59 | uint64_t(face) << 56 | uint64_t(i) << 28 | uint64_t(j);
    const auto [it, fresh] = known_.try_emplace(key, 0.0);
    if (fresh) {
        const double n = double(int64_t(kChunkQuads) << level);
        it->second = terrain_.surfaceHeight(cubeDirection(face, -1.0 + 2.0 * double(i) / n, -1.0 + 2.0 * double(j) / n), std::min(level + 5, kMaxOctaves));
    }
    return it->second;
}

void DrawnGround::offsets(const dvec3& dir, double out[kDrawnLevels], int from, int to) {
    double u, v;
    const int face = cubePlace(dir, u, v);
    const double ground = terrain_.surfaceHeight(dir);
    for (int k = std::max(from, 0); k <= std::min(to, kDrawnLevels - 1); ++k) {
        const int level = first_ + k;
        const int64_t n = int64_t(kChunkQuads) << level;
        const double a = (u + 1.0) * 0.5 * double(n), b = (v + 1.0) * 0.5 * double(n);
        const int64_t i = std::clamp(int64_t(a), int64_t(0), n - 1), j = std::clamp(int64_t(b), int64_t(0), n - 1);
        const double h = inQuad(a - double(i), b - double(j), [&](int di, int dj) { return vertex(level, face, i + di, j + dj); });
        out[k] = h - ground;
    }
}

double DrawnGround::coarsestKm(const dvec3& dir) const {
    double u, v;
    const int face = cubePlace(dir, u, v);
    // The radius of a chunk: half its longer diagonal, and its skirt (buildChunk).
    const double half = 1.0 / double(1 << first_), e = std::min(half, 0.01);
    const double diagonal = std::max(length(cubeDirection(face, u + e, v + e) - cubeDirection(face, u - e, v - e)),
                                     length(cubeDirection(face, u + e, v - e) - cubeDirection(face, u - e, v + e)));
    return kChunkSplitFactor * terrain_.radiusKm() * (0.5 * diagonal / e * half + 0.24 * half);
}

}  // namespace wx
