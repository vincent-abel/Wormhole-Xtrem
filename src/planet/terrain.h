// Procedural planet surface: height and colour as pure functions of a direction on the sphere,
// plus the mesh of one quadtree chunk of the cube-sphere.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "core/math.h"
#include "galaxy/system.h"
#include "planet/settlements.h"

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
    double siteFlatKm() const { return siteFlatKm_; }         // radius of the levelled ground
    // Axes of the site on the ground: east and north, perpendicular to siteDir().
    dvec3 siteEast() const;
    dvec3 siteNorth() const;
    // Every settlement of the planet, the gate city first when there is one (settlements.h); their
    // ground is levelled as the gate's is. Planned the first time it is needed, on any thread.
    const SettlementMap& settlements() const;

    // Raw terrain height in km relative to the reference radius. Negative means below sea level
    // on worlds that have a sea.
    double rawHeight(const dvec3& dir, int octaves) const;
    // The same for several numbers of octaves at once (each out[i] for octaves[i]), for the cost of
    // the largest alone.
    void rawHeights(const dvec3& dir, const int* octaves, int count, double* out) const;
    // Height of the surface one can stand on (sea surface included), in km above the radius.
    double surfaceHeight(const dvec3& dir, int octaves = kMaxOctaves) const;
    // Colour of the ground at a point before the layers of SurfaceLayers are laid on it (for a giant,
    // its clouds). `slope` is 0 on flat ground and 1 on a vertical wall. Under the sea it is the colour
    // the shore would have there.
    void color(const dvec3& dir, double rawH, double slope, float rgb[3]) const;

    // What of the look of the surface depends on its height or its latitude: the sea, the band above
    // the shore, the rock of the heights, the snow, the polar ice. The renderer works these out for
    // each pixel from the height between the vertices, so that coasts and snow lines follow the relief
    // instead of the triangles of the mesh. Every planet has four ground materials: main ground, rock,
    // secondary ground, snow.
    struct SurfaceLayers {
        bool sea = false;
        float shallow[3] = {0, 0, 0}, deep[3] = {0, 0, 0};
        float deepKm = 1.5;          // depth at which the sea has its deep colour
        bool mottledSea = false;     // a sea of lava: patches of its two colours instead of depth
        float seaIceLatitude = 2;    // sine of the latitude past which the sea is frozen (2: never)
        float shoreKm = 0;           // band of the shore colour above the sea level (0: none)
        float shore[3] = {0, 0, 0};
        bool shoreIsMaterial = false; // the band is also the secondary ground (sand)
        float rockSlope[2] = {0.2f, 0.5f}, rockSlopeShare = 1;   // rock where the ground is steep
        float rockHeightKm[2] = {0, 0};                          // and high (both 0: not by height)
        bool rockColored = false;    // the rock also shows in the colour seen from far
        float rock[3] = {0, 0, 0};
        float snowLineKm = 0, snowLineLatitude = 0, snowWidthKm = 0;   // snow above a line (width 0: none)
        float polarSnowLatitude = 2; // snow past this sine of the latitude (2: none)
        float snow[3] = {0, 0, 0};
        float flatsNoise[2] = {0, 0}; // secondary ground in patches of the coarse noise (both 0: none)
        float tint[3] = {1, 1, 1};   // the planet's own shade of every colour of the land
        // Height in km of the relief's features one kilometre across; a feature w km across rises
        // about detailKm * w^0.69, as the finer octaves of rawHeight() do.
        float detailKm = 0;
    };
    SurfaceLayers layers() const;

private:
    void naturalHeights(const dvec3& dir, const int* octaves, int count, double* out) const;
    double naturalHeight(const dvec3& dir, int octaves) const;
    double flatten(const dvec3& dir, double h) const;
    double noise(const dvec3& p) const;
    // Sums of the first 0, 1, ... `octaves` octaves into sums[0..octaves].
    void fbm(dvec3 p, int octaves, double gain, double* sums) const;
    double fbm(dvec3 p, int octaves, double gain) const;
    void ridged(dvec3 p, int octaves, double* sums) const;
    // The relief one walks on, from a few metres to a few kilometres across, of the planet's kind:
    // dunes, craters, ice ridges, hills. Each feature comes in with the octaves fine enough to show it.
    double groundRelief(const dvec3& dir, int octaves) const;
    double craters(const dvec3& posKm, double cellKm, double chance, uint64_t salt) const;

    std::array<uint8_t, 512> perm_;
    double radius_;
    PlanetType type_;
    bool sea_;
    double seaBias_;
    double amp_;
    double tempK_;
    dvec3 offset_;
    dvec3 wind_{1, 0, 0};          // the axis the dunes lie across
    uint64_t seed_ = 0;
    int maxLevel_;
    float tint_[3];
    bool site_ = false;
    dvec3 siteDir_{0, 0, 1};
    double siteHeight_ = 0, siteFlatKm_ = 0, siteBlendKm_ = 0;
    struct SettlementPlan;
    std::shared_ptr<SettlementPlan> settlements_;   // shared by the copies of this terrain
    Planet planet_;
};

struct ChunkVertex {
    float px, py, pz;
    uint32_t normal;          // x, y, z in signed 10-bit fractions (GL_INT_2_10_10_10_REV)
    uint8_t r, g, b;          // Terrain::color
    // Raw height in km (negative under the sea) and steepness (0 flat, 255 vertical) of the ground,
    // smoothed for the colours: two octaves fewer than the mesh's shape, whose finest features are as
    // small as its quads and would show their outline in every coast and snow line; and three fewer,
    // as the chunk's parent has them, which the renderer blends in while the chunk is far, so that
    // nothing jumps when it replaces its parent.
    uint8_t slope, parentSlope;
    uint8_t pad[3];
    float height, parentHeight;
};
static_assert(sizeof(ChunkVertex) == 32);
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
