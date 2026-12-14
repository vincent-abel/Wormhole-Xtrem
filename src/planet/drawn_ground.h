// The ground as it is drawn from afar: the mesh of a distant chunk has few vertices and leaves out the
// small relief, so it passes over a road that follows the real ground, or under it, by tens of metres.
// What lies on the ground and is seen from kilometres away takes its height from here.
#pragma once
#include <cstdint>
#include <unordered_map>

#include "planet/terrain.h"

namespace wx {

constexpr double kChunkSplitFactor = 8.0;    // a chunk is split when nearer than this many of its radii
constexpr int kDrawnLevels = 8;              // of detail, each half as fine as the one after it

// The face of the cube a direction goes through, and where on it, u and v in [-1, 1] (the inverse of
// cubeDirection).
int cubePlace(const dvec3& dir, double& u, double& v);
// The height (km) of the mesh of a chunk of that level at a direction (unit, planet frame), as drawn.
double meshHeight(const Terrain& terrain, int level, const dvec3& dir);

class DrawnGround {
public:
    explicit DrawnGround(const Terrain& terrain);
    // How much higher than the real ground (km) the mesh of each level is there, the coarsest first;
    // only the levels `from` to `to` are worked out (the others of `out` are left as they are).
    void offsets(const dvec3& dir, double out[kDrawnLevels], int from = 0, int to = kDrawnLevels - 1);
    // Further than this (km) only the coarsest of the levels is drawn near there; each of the next ones
    // is from half that distance.
    double coarsestKm(const dvec3& dir) const;

private:
    double vertex(int level, int face, int64_t i, int64_t j);
    const Terrain& terrain_;
    int first_ = 0;                          // the coarsest level
    std::unordered_map<uint64_t, double> known_;      // heights of the vertices met so far
};

}  // namespace wx
