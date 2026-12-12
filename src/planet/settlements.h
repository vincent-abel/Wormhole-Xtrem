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
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "galaxy/system.h"
#include "planet/civilization.h"

namespace wx {

enum class SettlementKind : uint8_t { Hamlet = 0, Village, Town, City, Metropolis };

struct Settlement {
    dvec3 dir{0, 0, 1};        // unit vector from the planet's centre
    double heightKm = 0;       // height of the levelled ground, as Terrain::rawHeight gives it
    double flatKm = 0;         // radius of the levelled ground
    double blendKm = 0;        // where the ground is back to its natural relief
    float radiusM = 0;         // of the built area
    SettlementKind kind = SettlementKind::Village;
    bool gate = false;         // the city round the gate (levelled by Terrain itself)
    uint64_t seed = 0;
    // The roads that leave it towards its nearest neighbours (SettlementMap works them out): their
    // bearings in its own frame (radians from east towards north, see settlementAxes).
    float exits[3] = {0, 0, 0};
    uint8_t exitCount = 0;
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

// Every settlement of a planet besides the gate city: none on a world without a civilization. A
// terran world that has one gets a couple of thousand, most of them villages and hamlets, gathered
// round the gate city and round a few other centres; an ocean world fewer; a desert or an icy one a
// hundred outposts; a bare or molten world none. Their kinds do not depend on the era (an old
// people's town is a large village: settlementRadiusM), so that a world shown in another era keeps
// its ground. They keep to dry land (`sea`: the world has a sea at
// height 0), off the poles, off steep slopes, and apart from each other and from `gate` (if any:
// the gate city, as levelled by Terrain).
std::vector<Settlement> planSettlements(const Planet& planet, double radiusKm, bool sea, const Settlement* gate, const GroundHeight& height);

// The plan of a planet, with a grid to find in constant time the settlement whose levelled ground
// is under a point.
class SettlementMap {
public:
    SettlementMap() = default;
    SettlementMap(std::vector<Settlement> list, double radiusKm);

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

private:
    static constexpr double kCellKm = 4.0;
    uint64_t cellKey(const dvec3& dir) const {
        const dvec3 p = dir * (radiusKm_ / kCellKm);
        const auto axis = [](double v) { return uint64_t(int64_t(std::floor(v)) + (int64_t(1) << 20)) & ((uint64_t(1) << 21) - 1); };
        return (axis(p.x) << 42) | (axis(p.y) << 21) | axis(p.z);
    }
    std::vector<Settlement> list_;
    double radiusKm_ = 1;
    std::unordered_map<uint64_t, std::vector<uint32_t>> grid_;
};

}  // namespace wx
