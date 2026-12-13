// What stands on the ground of a site, as flat footprints a body or a parked ship must keep off: the
// buildings (each as its whole lot), the gate and its console, the things of a formal plaza (trees,
// fountains, planters, lamps), and whatever is added afterwards (parked ships). Found by cells, so a
// point is answered in constant time however large the city.
#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "planet/site.h"

namespace wx {

class SiteObstacles {
public:
    // `reachM`: the furthest a distance is ever needed; beyond it every answer is reachM.
    explicit SiteObstacles(double reachM = 6.0) : reach_(reachM) {}
    SiteObstacles(const Site& site, double reachM);

    void addCircle(double x, double z, double radius);
    // A rectangle of half sides hw (along (cos yaw, sin yaw)) and hd, turned about its centre.
    void addRect(double x, double z, double hw, double hd, double yaw);
    // A hull lying along (dirX, dirZ): a row of circles of `halfWidth` over its length.
    void addHull(double x, double z, double dirX, double dirZ, double halfLength, double halfWidth);

    // Signed distance from a point to the nearest footprint: negative inside one, at most reachM.
    double distance(double x, double z) const;
    // The way out of the nearest footprints (a unit vector, or zero where nothing is within reach).
    void away(double x, double z, double& gx, double& gz) const;
    double reach() const { return reach_; }
    size_t size() const { return shapes_.size(); }

private:
    struct Shape {
        float x, z, hw, hd, c, s;   // a circle when hd < 0, of radius hw
    };
    void insert(const Shape& shape, double bound);
    static uint64_t key(int64_t cx, int64_t cz) { return (uint64_t(uint32_t(int32_t(cx))) << 32) | uint64_t(uint32_t(int32_t(cz))); }
    double cell() const { return 16.0; }

    double reach_;
    std::vector<Shape> shapes_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells_;
};

}  // namespace wx
