#include "planet/site_obstacles.h"

#include <algorithm>
#include <cmath>

namespace wx {

SiteObstacles::SiteObstacles(const Site& site, double reachM) : reach_(reachM) {
    for (const Building& b : site.buildings) addRect(b.x, b.z, b.halfW, b.halfD, b.yaw);
    if (site.gate) {
        addCircle(0.0, 0.0, 10.5);
        addCircle(0.0, -kConsoleDistanceM, 1.6);
        addRect(0.0, -kConsoleDistanceM * 0.5 - 0.75, 3.6, kConsoleDistanceM * 0.5 + 0.75, 0.0);   // the way up from the console
    }
    if (hasFormalPlaza(site))
        for (const PlazaThing& t : plazaThings()) {
            if (t.halfW > 0) addRect(t.x, t.z, t.halfW, t.halfD, t.yaw);
            else addCircle(t.x, t.z, std::max(double(t.radius), 0.3));
        }
}

void SiteObstacles::insert(const Shape& shape, double bound) {
    const uint32_t index = uint32_t(shapes_.size());
    shapes_.push_back(shape);
    const double grow = bound + reach_, size = cell();
    const int64_t x0 = int64_t(std::floor((shape.x - grow) / size)), x1 = int64_t(std::floor((shape.x + grow) / size));
    const int64_t z0 = int64_t(std::floor((shape.z - grow) / size)), z1 = int64_t(std::floor((shape.z + grow) / size));
    for (int64_t cx = x0; cx <= x1; ++cx)
        for (int64_t cz = z0; cz <= z1; ++cz) cells_[key(cx, cz)].push_back(index);
}

void SiteObstacles::addCircle(double x, double z, double radius) { insert({float(x), float(z), float(radius), -1.0f, 1.0f, 0.0f}, radius); }

void SiteObstacles::addRect(double x, double z, double hw, double hd, double yaw) {
    insert({float(x), float(z), float(hw), float(hd), float(std::cos(yaw)), float(std::sin(yaw))}, std::hypot(hw, hd));
}

void SiteObstacles::addHull(double x, double z, double dirX, double dirZ, double halfLength, double halfWidth) {
    const double len = std::max(std::hypot(dirX, dirZ), 1e-9);
    dirX /= len;
    dirZ /= len;
    const double span = std::max(halfLength - halfWidth, 0.0);
    const int count = std::max(1, int(std::ceil(span / std::max(halfWidth * 0.7, 0.5))) + 1);
    for (int k = 0; k < count; ++k) {
        const double t = count == 1 ? 0.0 : -span + 2.0 * span * k / (count - 1);
        addCircle(x + dirX * t, z + dirZ * t, halfWidth);
    }
}

double SiteObstacles::distance(double x, double z) const {
    const auto it = cells_.find(key(int64_t(std::floor(x / cell())), int64_t(std::floor(z / cell()))));
    double best = reach_;
    if (it == cells_.end()) return best;
    for (uint32_t index : it->second) {
        const Shape& s = shapes_[index];
        const double dx = x - s.x, dz = z - s.z;
        double d;
        if (s.hd < 0) {
            d = std::hypot(dx, dz) - s.hw;
        } else {
            const double u = std::fabs(dx * s.c + dz * s.s) - s.hw, v = std::fabs(-dx * s.s + dz * s.c) - s.hd;
            d = std::hypot(std::max(u, 0.0), std::max(v, 0.0)) + std::min(std::max(u, v), 0.0);
        }
        best = std::min(best, d);
    }
    return best;
}

void SiteObstacles::away(double x, double z, double& gx, double& gz) const {
    constexpr double e = 0.2;
    gx = distance(x + e, z) - distance(x - e, z);
    gz = distance(x, z + e) - distance(x, z - e);
    const double len = std::hypot(gx, gz);
    if (len < 1e-6) {
        gx = gz = 0;
        return;
    }
    gx /= len;
    gz /= len;
}

}  // namespace wx
