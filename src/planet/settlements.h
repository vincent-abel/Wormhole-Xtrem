// The settlements of an inhabited planet: hamlets, villages, towns and cities spread over its land,
// besides the city round its gate. Where each stands, how large it is and its seed follow from the
// planet alone, so every machine agrees; the era and the state of a settlement follow from those of
// the planet's civilization, worked out by the game.
//
// The ground under each settlement is levelled (Terrain::rawHeight), so the plan is made once per
// planet, the first time a height is asked, and kept in a SettlementMap that finds quickly whether
// a point is near one.
#pragma once
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "galaxy/system.h"
#include "planet/bridges.h"
#include "planet/civilization.h"

namespace wx {

enum class SettlementKind : uint8_t { Hamlet = 0, Village, Town, City, Metropolis };

constexpr int kMaxExits = 4;

struct Settlement {
    dvec3 dir{0, 0, 1};        // unit vector from the planet's centre
    double heightKm = 0;       // height of the levelled ground, as Terrain::rawHeight gives it
    double flatKm = 0;         // radius of the levelled ground
    double blendKm = 0;        // where the ground is back to its natural relief
    float radiusM = 0;         // of the built area
    SettlementKind kind = SettlementKind::Village;
    bool gate = false;         // the city round the gate (levelled by Terrain itself)
    uint64_t seed = 0;
    // The roads that leave it (SettlementMap works them out): their bearings in its own frame (radians
    // from east towards north, see settlementAxes). The first `joined` go on across the country to a
    // neighbour; the others are tracks that end among its own fields.
    float exits[kMaxExits] = {0, 0, 0, 0};
    uint8_t exitCount = 0, joined = 0;
};

// The frame a settlement is laid out in: x east, z north on its levelled ground.
inline void settlementAxes(const dvec3& dir, dvec3& east, dvec3& north) {
    east = normalize(cross(dvec3(0, 1, 0), dir));
    north = cross(dir, east);
}

// The ground round a settlement, in the metres of its frame, shared by everything that draws or
// plants it: the built area, the roads that leave it and wind through its fields, and the fields
// themselves, a patchwork of parcels with hedges between them. The renderers repeat these sums in
// their shaders (settlementGroundGlsl), so trees and rocks keep off what is drawn.
enum class SettlementGround : uint8_t { Wild = 0, Built, Road, Field, Hedge };
// The outer edge of the fields round a settlement of that kind, whatever the era.
double fieldsRadiusM(SettlementKind kind);
// Where they start from its centre: the built ground of the middle eras, so that the parcels do not
// depend on the era either.
double fieldsStartM(SettlementKind kind);
// The radius of the built ground (yards and lanes) of a settlement whose built area has that radius.
inline double builtGroundM(double radiusM) { return radiusM * 1.1 + 15.0; }
double roadHalfWidthM(SettlementKind kind);
// How far from its centre the tracks that join no neighbour end.
inline double trackEndM(SettlementKind kind) { return fieldsRadiusM(kind) * 0.6; }
constexpr double kRoadWanderM = 9.0, kRoadWaveM = 160.0;   // how the roads wind: amplitude and wavelength
// The 32 bits of a settlement's seed the shaders know it by.
inline uint32_t groundSeed(uint64_t seed) { return uint32_t(seed ^ (seed >> 32)); }
// The same hash in C++ and in GLSL.
inline uint32_t groundHash(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
inline float groundUnit(uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); }
// The sideways offset (metres) of road `exit` at `t` metres from the centre along its bearing.
double roadOffsetM(uint32_t seed, int exit, double t);
// Distance (metres) from a point of the frame to the middle of the nearest road leaving the
// settlement, up to `reachM` from its centre; 1e9 when there is none.
double roadDistanceM(const Settlement& s, double x, double z, double reachM);
// The parcel of the fields under a point: which one (its hash), how far the point is from its edge,
// what grows there (0..1), and whether it is sown (else left to the wild).
struct FieldParcel {
    uint32_t id = 0;
    float edgeM = 0;
    float crop = 0;
    bool sown = false;
};
FieldParcel fieldParcelAt(uint32_t seed, double x, double z, double builtM, double fieldsM);
// What covers the ground at (x, z) metres in the frame of a settlement.
SettlementGround settlementGroundAt(const Settlement& s, double x, double z);

const char* settlementKindName(SettlementKind kind);   // "Hamlet", "Village", ...
// Parses the lower-case names used on the command line ("hamlet", "village", "town", "city",
// "metropolis"). False when the name is unknown.
bool parseSettlementKind(const char* name, SettlementKind& kind);
// The radius of the built area of a settlement of that kind, in metres, for the planet's era.
double settlementRadiusM(SettlementKind kind, CivilizationEra era);

// Natural height of the ground (km, negative under the sea) at a direction, with that many octaves.
using GroundHeight = std::function<double(const dvec3& dir, int octaves)>;

// The river or the lake nearest to a direction: how far its bank is, about, and which side of it one is on
// (-1 or 1; 0 when there is none near).
struct WaterSide {
    double bankKm = 1e9;
    int side = 0;
};
using WaterNear = std::function<WaterSide(const dvec3& dir)>;

// A road between two neighbouring settlements, from the edge of the fields of one to that of the other
// (to the streets of the gate city, whatever its size in its era).
struct RoadLink {
    uint32_t a = 0, b = 0;         // indices into SettlementMap::list()
    int exitA = -1, exitB = -1;    // the exit of each it leaves by; -1 for the gate city
    int bridge = -1;               // the bridge it crosses a river by (SettlementMap::bridges), or -1
};
struct RoadPoint {
    dvec3 dir;                     // unit vector from the planet's centre
    double heightKm = 0;           // of the ground there, or of the deck
    bool bridge = false;           // on a bridge
};
struct RoadPath {
    std::vector<RoadPoint> points;     // every kRoadStepM metres or so
    double halfWidthA = 2, halfWidthB = 2;   // metres, at each end
};
constexpr double kRoadStepM = 15.0;
// Finds a place for a bridge between two points with a river between them, at most `asideKm` from the
// straight line (findBridge).
using BridgeFinder = std::function<bool(const dvec3& from, const dvec3& to, double asideKm, double halfWidthM, Bridge& out)>;
constexpr size_t kMostBridges = 90;        // on a planet,
constexpr double kBridgesApartKm = 4.0;    // and no nearer to each other than this

// Every settlement of a planet besides the gate city: none on a world without a civilization. A
// terran world that has one gets a couple of thousand, most of them villages and hamlets, gathered
// round the gate city and round a few other centres; an ocean world fewer; a desert or an icy one a
// hundred outposts; a bare or molten world none. Their kinds do not depend on the era (an old
// people's town is a large village: settlementRadiusM), so that a world shown in another era keeps
// its ground. They keep to dry land (`sea`: the world has a sea at
// height 0), off the poles, off steep slopes, and apart from each other and from `gate` (if any:
// the gate city, as levelled by Terrain).
// `fords`: where a river can be bridged, each with the spots on either bank a hamlet or a village may
// stand on to have the bridge between them.
struct Ford {
    std::vector<dvec3> banks[2];
};
std::vector<Settlement> planSettlements(const Planet& planet, double radiusKm, bool sea, const Settlement* gate, const GroundHeight& height, const std::vector<Ford>& fords = {});

// The plan of a planet, with a grid to find in constant time the settlement whose levelled ground
// is under a point.
class SettlementMap {
public:
    SettlementMap() = default;
    // `height`: the ground before the settlements are levelled (the gate's site already is), to find
    // the way of the roads; without it no road goes past the fields. `water`: the rivers, if there are any;
    // the roads stay on their side of them, or cross them where `finder` finds room for a bridge.
    SettlementMap(std::vector<Settlement> list, double radiusKm, GroundHeight height = {}, bool sea = false, WaterNear water = {}, BridgeFinder finder = {});

    const std::vector<Settlement>& list() const { return list_; }
    bool empty() const { return list_.empty(); }
    // The height `h` of the natural ground at `dir`, levelled where a settlement stands (the gate
    // city excepted).
    double flatten(const dvec3& dir, double h) const {
        if (grid_.empty()) return h;
        const auto it = grid_.find(cellKey(dir));
        if (it == grid_.end()) return h;
        for (uint32_t index : it->second) {
            const Settlement& s = list_[index];
            const double distanceKm = length(dir - s.dir) * radiusKm_;
            if (distanceKm < s.blendKm) return lerp(s.heightKm, h, smoothstep(s.flatKm, s.blendKm, distanceKm));
        }
        return h;
    }
    // The settlement whose levelled ground is under a direction (the gate city excepted), or null.
    const Settlement* under(const dvec3& dir) const {
        if (grid_.empty()) return nullptr;
        const auto it = grid_.find(cellKey(dir));
        if (it == grid_.end()) return nullptr;
        for (uint32_t index : it->second)
            if (length(dir - list_[index].dir) * radiusKm_ < list_[index].flatKm) return &list_[index];
        return nullptr;
    }
    // The settlement nearest to a direction, and its distance over the ground in km; -1 when there
    // is none.
    int nearest(const dvec3& dir, double* distanceKm = nullptr) const;
    // What covers the ground at a direction: the built area, a road or the fields of a settlement (the
    // gate city excepted), or Wild.
    SettlementGround groundAt(const dvec3& dir) const;

    // The roads between neighbours. Which places they join is known at once; the way each one takes over
    // the ground, along the gentle slopes and round the water, is worked out the first time it is asked
    // for (a few milliseconds, on any thread) and kept.
    const std::vector<RoadLink>& roads() const { return links_; }
    const RoadPath& road(size_t link) const;
    const std::vector<Bridge>& bridges() const { return bridges_; }
    // The roads that leave a settlement.
    const std::vector<uint32_t>& roadsOf(size_t settlement) const { return linksOf_[settlement]; }
    // Distance (metres) from a direction to the edge of the nearest of these roads, when one passes
    // within a few tens of metres; 1e9 otherwise. Negative on the road.
    double countryRoadM(const dvec3& dir) const;

private:
    struct RoadStore;
    void joinNeighbours();
    void layRoad(size_t link, RoadPath& out) const;
    double levelled(const dvec3& dir, int octaves) const { return flatten(dir, height_(dir, octaves)); }
    static constexpr double kCellKm = 4.0;
    uint64_t cellKey(const dvec3& dir) const {
        const dvec3 p = dir * (radiusKm_ / kCellKm);
        const auto axis = [](double v) { return uint64_t(int64_t(std::floor(v)) + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
        return (axis(p.x) << 42) | (axis(p.y) << 21) | axis(p.z);
    }
    std::vector<Settlement> list_;
    double radiusKm_ = 1;
    std::unordered_map<uint64_t, std::vector<uint32_t>> grid_;
    GroundHeight height_;
    bool sea_ = false;
    WaterNear water_;
    BridgeFinder finder_;
    std::vector<Bridge> bridges_;
    bool parted(const dvec3& a, const dvec3& b) const;   // whether a river runs between two places
    std::vector<RoadLink> links_;
    std::vector<std::vector<uint32_t>> linksOf_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> roadGrid_;   // the roads that may pass by a cell
    std::shared_ptr<RoadStore> store_;
};

}  // namespace wx
