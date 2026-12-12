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
};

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
