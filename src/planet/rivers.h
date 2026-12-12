// The rivers of a planet. Where they may run is given by a field, the distance to the nearest one, that the
// terrain draws from noise; here each of its lines is followed over the land once, and cut into rivers that
// fall from a spring to a lake or to the sea. That gives every river the level of its water, which never
// rises on the way down, and its width, which grows from the spring on.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

#include "core/math.h"

namespace wx {

// What the terrain knows of a point on or near a line where a river may run.
struct RiverGround {
    double levelKm = 0;        // where the water would stand if it followed the ground; 0 at the sea and under it
    double lake = 0;           // how much the river widens into a lake there, 0 to 1
    bool flows = false;        // whether a river may run there at all
    bool sea = false;
    bool taken = false;        // another line runs there too (RiverMap's own)
};

// A place along a river.
struct RiverPoint {
    dvec3 dir;                 // unit vector from the planet's centre
    float levelKm = 0;         // of the water
    float halfKm = 0;          // half its width, lakes left out
    float lake = 0;            // at least this much of a lake: 1 where a river ends in one
    float valley = 0;          // 1 along the river; it falls to 0 beyond the spring
};

// One river: its points from the spring down.
struct River {
    uint32_t first = 0, count = 0;
    bool toSea = false;        // it ends in the sea; otherwise in a lake
};

class RiverMap {
public:
    // The distance to the nearest line where a river may run, negative on one side of it, and how it grows
    // along the ground there, per km; and, more quickly, whether it is negative.
    using Distance = std::function<double(const dvec3& dir, dvec3& slope)>;
    using Left = std::function<bool(const dvec3& dir)>;
    using Ground = std::function<RiverGround(const dvec3& dir)>;

    RiverMap() = default;
    RiverMap(double radiusKm, const Left& left, const Distance& distance, const Ground& ground);

    // The river near a point: that of its places, each weighing the more the nearer it is, so that nothing
    // breaks between two rivers or two bends of one. False where there is none within kReachKm.
    // `awayKm` takes the distance to the nearest of them.
    bool at(const dvec3& dir, RiverPoint& out, double* awayKm = nullptr) const;
    // False where there is surely none: a quick first look.
    bool any(const dvec3& dir) const { return cellAt(dir) != nullptr; }
    bool empty() const { return cells_.empty(); }

    const std::vector<River>& rivers() const { return rivers_; }
    const std::vector<RiverPoint>& points() const { return points_; }

    static constexpr double kReachKm = 17.0;
    // From its spring on, a river is this long to count.
    static constexpr double kShortestKm = 18.0;

private:
    struct Cell {
        uint64_t key = ~0ull;
        uint32_t first = 0, count = 0;
    };
    const Cell* cellAt(const dvec3& dir) const;
    void addLine(const std::vector<dvec3>& dirs, const std::vector<RiverGround>& ground, bool closed);
    void addRiver(const std::vector<dvec3>& dirs, const std::vector<RiverGround>& ground, size_t spring, size_t end);
    void index();

    double radiusKm_ = 1;
    std::vector<RiverPoint> points_;
    std::vector<River> rivers_;
    std::vector<Cell> cells_;             // a table by hash, a power of two long
    std::vector<uint32_t> segments_;      // of each cell: the first point of each stretch within reach
};

}  // namespace wx
