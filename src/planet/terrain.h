// Procedural planet surface: height and colour as pure functions of a direction on the sphere,
// plus the mesh of one quadtree chunk of the cube-sphere.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "core/math.h"
#include "galaxy/system.h"
#include "planet/rivers.h"
#include "planet/settlements.h"

namespace wx {

constexpr int kChunkQuads = 64;                 // quads along one chunk edge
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
    // The same, with the level of the water there: the sea, a lake or a river, which covers the ground where
    // it is lower. Where there is none near, far below any ground.
    double rawHeight(const dvec3& dir, int octaves, double& waterKm) const;
    // Whether a river or a lake (not the sea) lies within about that many km: up to twice as far or half.
    bool nearWater(const dvec3& dir, double withinKm) const;
    // Half the width of the water there at its narrowest, of the river or the lake nearest to a place, and
    // the distance to its middle, negative on one side of it; about, as nearWater tells. False where there
    // is none within some kilometres.
    bool waterAt(const dvec3& dir, double& halfKm, double& middleKm, double& levelKm) const;
    // The rivers of the planet, each from its spring to the lake or the sea it ends in. Worked out the first
    // time they are needed, on any thread (up to about a second on a large world with much land).
    const RiverMap& rivers() const;
    // The same for several numbers of octaves at once (each out[i] for octaves[i]), for the cost of
    // the largest alone. The valleys of the rivers are in all of them as the largest has them.
    void rawHeights(const dvec3& dir, const int* octaves, int count, double* out) const;
    // Height of the surface one can stand on (sea, lakes and rivers included), in km above the radius.
    double surfaceHeight(const dvec3& dir, int octaves = kMaxOctaves) const;
    // Depth of the open water there, in km: 0 on land, on frozen water and on lava, which bear a walker.
    double waterDepth(const dvec3& dir) const;
    // Colour of the ground at a point before the layers of SurfaceLayers are laid on it (for a giant,
    // its clouds). `slope` is 0 on flat ground and 1 on a vertical wall. Under the sea it is the colour
    // the shore would have there.
    void color(const dvec3& dir, double rawH, double slope, float rgb[3]) const;

    // What covers the ground at a point, by the region it lies in (forest, dry scrub, bare heights...),
    // each a share from 0 to 1. color() paints the same regions; the renderer lays the secondary ground
    // where it is dry and the rock where it is bare, and the wild cover plants its trees in the forests.
    struct Cover {
        float forest = 0;    // trees grow here, in their patches
        float dry = 0;       // dry ground: sand, dirt or stones (the secondary material); on a lava world, molten rock
        float bare = 0;      // bare rock, where nothing grows
    };
    Cover cover(const dvec3& dir, double rawH) const;
    // The same with the height of the ground and the level of the water there (as rawHeight), for little
    // more than the cost of the height alone.
    Cover cover(const dvec3& dir, int octaves, double& rawH, double& waterKm) const;
    // Both at once, for the cost of one.
    void color(const dvec3& dir, double rawH, double slope, float rgb[3], Cover& cover) const;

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
        float strata = 0;            // how much the layers of the rock show as bands in the steep ground (0: none)
        float flatsNoise[2] = {0, 0}; // secondary ground in patches of the coarse noise (both 0: none)
        float tint[3] = {1, 1, 1};   // the planet's own shade of every colour of the land
        // Height in km of the relief's features one kilometre across; a feature w km across rises
        // about detailKm * w^0.69, as the finer octaves of rawHeight() do.
        float detailKm = 0;
    };
    SurfaceLayers layers() const;

    // A place in the wild worth landing on, the same on every visit: level ground in a valley or at
    // the foot of the heights (a range, mesas, a volcano), with summits that rise well above the horizon;
    // on a living world by a lake, a river or the sea where it can be, among woods or meadow; on a lava
    // world by the lava. `toward` is the way to look from there, along the ground.
    struct Vista {
        dvec3 dir{0, 0, 1};
        dvec3 toward{1, 0, 0};
    };
    Vista vista() const;

    // The volcanoes within some hundreds of km of a place.
    struct Volcano {
        dvec3 dir;                 // of its crater
        double craterKm = 0;       // radius of the floor of the crater
        double floorKm = 0;        // height of that floor
        uint64_t key = 0;
    };
    std::vector<Volcano> volcanoes(const dvec3& dir) const;

private:
    // The shape of the land of a kind of world: how high and how many of each kind of relief.
    struct Shape {
        double mountainKm = 0;     // height of the ranges where they are fullest
        double mountainShare = 0;  // 0 to 1: how much of the land the ranges cover
        double plainKm = 0.08;     // height of the gentle swell of the plains, features 60 km across
        double hillKm = 0;         // the same in the hilly regions
        double plateauKm = 0;      // height of one step of the plateaus and mesas (0: none)
        double plateauSteps = 0;   // steps for one unit of their noise
        double plateauShare = 0;
        double canyonKm = 0;       // depth of the canyons, with steep walls and a flat floor (0: none)
        double canyonShare = 0;
        bool canyonFloor = false;  // a land of canyons, with mesas as steep
        double riverShare = 0;     // how much of the land has rivers and lakes, in their valleys (0: none)
        double duneKm = 0;         // height of the great dunes of the sand seas
        double volcanoKm = 0;      // height of the largest volcanoes (0: none)
        double craterShare = 0;    // how much of the ground the fields of great craters cover
        double scarpKm = 0;        // height of the long cliffs that wind across the plains
        double glacierKm = 0;      // ice filling the valleys up to this far below the heights (0: none)
    };
    // The regions round a point, each a share from 0 to 1, from noise far coarser than the relief so
    // that they blend into each other over tens of kilometres; and the warped position the relief is
    // drawn from.
    struct Regions {
        dvec3 q;
        double mountains = 0, hills = 0, plateau = 0, canyon = 0;
        double moisture = 0;       // -1 dry to 1 wet
        double special = 0;        // the kind's own region: sand seas, glaciers, crater fields, lava plains
        double river = 0;          // the valley of a river, 0 far from any of them and above their springs
        double riverHalf = 0;      // half the width of the river, km
        double riverLevel = 0;     // where its water stands, km
        double riverKm = 0;        // distance to the middle of the river, negative on one side of it
        double wet = 0;            // 0 where no water runs in the valley: a line too near another river to have its own
        double lake = 0;           // how much the river widens into a lake there
        // Worked out with the heights of the point (naturalHeights):
        double valley = 0;         // the floor of the valley of a river
        double scree = 0;          // fallen stones at the foot of its walls
        double water = 0;          // level of the water, km
        double terrace = 0;        // steps of the plateaus and mesas below the point
        double foot = 0, rim = 0;  // how near a cliff of theirs is, above the point and below it
    };
    static Shape landShape(PlanetType type, uint64_t seed);
    Regions regionsAt(const dvec3& dir) const;
    // Where the rivers are worked out from: the lines along which a noise crosses zero.
    RiverGround riverGround(const dvec3& dir) const;
    std::vector<Ford> findFords(const BridgeFinder& finder) const;     // where people may settle to bridge a river
    double riverDistance(const dvec3& q, double beyondKm) const;   // from Regions::q; 1e9 when further than that
    double riverDistance(const dvec3& q, dvec3& slope) const;      // and how it grows along each axis of q
    bool riverLeft(const dvec3& q) const;                          // whether that distance is negative: much quicker
    dvec3 warpAt(const dvec3& p) const;
    void naturalHeights(const dvec3& dir, const int* octaves, int count, double* out) const;
    // The same with the regions of the point already worked out.
    void naturalHeights(const dvec3& dir, Regions& r, const int* octaves, int count, double* out) const;
    void colorAt(const dvec3& dir, const Regions& r, double rawH, double slope, float rgb[3], Cover& cover) const;
    double naturalHeight(const dvec3& dir, int octaves) const;
    double flatten(const dvec3& dir, double h) const;
    double drained(const dvec3& dir, double water) const;   // the level of the water, none on the ground of the gate
    double noise(const dvec3& p) const;
    double noise(const dvec3& p, dvec3& slope) const;       // and how it grows along each axis
    // Sums of the first 0, 1, ... `octaves` octaves into sums[0..octaves].
    void fbm(dvec3 p, int octaves, double gain, double* sums) const;
    double fbm(dvec3 p, int octaves, double gain) const;
    void ridged(dvec3 p, int octaves, double gain, double* sums) const;
    // The relief one walks on, from a few metres to a few kilometres across, of the planet's kind:
    // dunes, craters, ice ridges, hills. Each feature comes in with the octaves fine enough to show it.
    // Added to out[i] for octaves[i], each feature worked out once.
    void groundRelief(const dvec3& dir, const Regions& r, const int* octaves, int count, double* out) const;
    double craters(const dvec3& posKm, double cellKm, double chance, uint64_t salt) const;
    // Volcanic cones with a crater at the top, one at most in each cell of a grid `cellKm` across;
    // `lava`, if given, takes the share of molten rock there, in the craters and the flows below them.
    double cones(const dvec3& posKm, double cellKm, double chance, uint64_t salt, double* lava = nullptr) const;

    struct ConeFlow;
    static ConeFlow coneFlow(uint64_t& k);
    // Bearing of a flow at a distance x (0 to 1) down its volcano, round the axis.
    double flowBearing(uint64_t key, const ConeFlow& flow, int index, double x) const;

    std::array<uint8_t, 512> perm_;
    double radius_;
    PlanetType type_;
    bool sea_;
    double seaBias_;
    Shape shape_;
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
    struct RiverPlan;
    std::shared_ptr<RiverPlan> rivers_;             // worked out the first time it is needed
    struct VistaPlan;
    std::shared_ptr<VistaPlan> vista_;              // found the first time it is asked for
    Vista findVista() const;
    struct Panorama;
    Panorama lookRound(const dvec3& dir, double h, int bearings, const double* km, int count) const;
    Planet planet_;

    // It works out the regions of each vertex once, for its heights and its colour.
    friend struct ChunkMesh buildChunk(const Terrain& terrain, int face, int level, int ci, int cj);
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
    uint8_t dry, bare;        // Terrain::Cover, 0 to 255
    uint8_t cliff;            // how near the cliff of a mesa is, 0 to 255: seen from orbit, it is shaded with its shadow
    float height, parentHeight;
    float water;              // level of the water there in km, above the ground where it is covered
};
static_assert(sizeof(ChunkVertex) == 36);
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
