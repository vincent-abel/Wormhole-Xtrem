// Procedural planet surface: height and colour as pure functions of a direction on the sphere,
// plus the mesh of one quadtree chunk of the cube-sphere.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/math.h"
#include "galaxy/system.h"

namespace wx {

constexpr int kChunkQuads = 32;                 // quads along one chunk edge
constexpr int kChunkGrid = kChunkQuads + 3;     // vertices per side, including the skirt ring
constexpr int kMaxOctaves = 24;

class Terrain {
public:
    explicit Terrain(const Planet& planet);

    double radiusKm() const { return radius_; }
    PlanetType type() const { return type_; }
    bool hasSea() const { return sea_; }
    bool solid() const { return isLandable(type_); }
    // Deepest quadtree level worth generating (about 2 m between vertices).
    int maxLevel() const { return maxLevel_; }

    // The gate site, on worlds that have one: a patch of ground levelled around a chosen point.
    bool hasSite() const { return site_; }
    const dvec3& siteDir() const { return siteDir_; }        // unit vector from the planet's centre
    double siteHeightKm() const { return siteHeight_; }       // height of the levelled ground
    // Axes of the site on the ground: east and north, perpendicular to siteDir().
    dvec3 siteEast() const;
    dvec3 siteNorth() const;

    // Raw terrain height in km relative to the reference radius. Negative means below sea level
    // on worlds that have a sea.
    double rawHeight(const dvec3& dir, int octaves) const;
    // Height of the surface one can stand on (sea surface included), in km above the radius.
    double surfaceHeight(const dvec3& dir, int octaves = kMaxOctaves) const;
    // Surface colour for a point. `slope` is 0 on flat ground and 1 on a vertical wall.
    void color(const dvec3& dir, double rawH, double slope, float rgb[3]) const;
    // Shares of the four ground materials of this planet at a point (they sum to 255):
    // main ground, rock, secondary ground, snow. See materialLayers().
    void materials(const dvec3& dir, double rawH, double slope, uint8_t out[4]) const;

private:
    double naturalHeight(const dvec3& dir, int octaves) const;
    double noise(const dvec3& p) const;
    double fbm(dvec3 p, int octaves, double gain) const;
    double ridged(dvec3 p, int octaves) const;

    std::array<uint8_t, 512> perm_;
    double radius_;
    PlanetType type_;
    bool sea_;
    double seaBias_;
    double amp_;
    double tempK_;
    dvec3 offset_;
    dvec3 axis_;       // the planet's north pole: the bands of a giant run round it
    int maxLevel_;
    float tint_[3];
    bool site_ = false;
    dvec3 siteDir_{0, 0, 1};
    double siteHeight_ = 0, siteFlatKm_ = 0, siteBlendKm_ = 0;
};

struct ChunkVertex {
    float px, py, pz;
    float nx, ny, nz;
    uint8_t r, g, b, a;
    uint8_t m0, m1, m2, m3;   // material shares
};
struct ChunkMesh {
    dvec3 center;      // km, relative to the planet centre
    double radius;     // bounding radius around the centre, km
    std::vector<ChunkVertex> vertices;   // kChunkGrid * kChunkGrid, relative to `center`
};

// Direction on the unit sphere for a point of a cube face, u and v in [-1, 1].
dvec3 cubeDirection(int face, double u, double v);
ChunkMesh buildChunk(const Terrain& terrain, int face, int level, int ci, int cj);
// Index list shared by every chunk (triangles).
std::vector<uint32_t> chunkIndices();

}  // namespace wx
