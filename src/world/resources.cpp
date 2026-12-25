// What lies on the worlds (world/resources.h).
#include "world/resources.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "planet/civilization.h"
#include "planet/terrain.h"
#include "world/gameplay.h"

namespace wx {

namespace {

constexpr uint32_t kFirstDebris = 200;

dvec3 offsetOnGround(const dvec3& dir, double eastM, double northM, double radiusKm) {
    const dvec3 up = normalize(dir);
    const dvec3 side = std::fabs(up.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
    const dvec3 east = normalize(cross(side, up)), north = cross(up, east);
    return normalize(up + (east * eastM + north * northM) / (radiusKm * 1000.0));
}

// Dry and fairly level ground away from the poles and from the gate: the levellest of a few tries.
// False on a world that shows none (an ocean).
bool openGround(const Terrain& terrain, Rng& rng, dvec3& out) {
    constexpr int kOctaves = 14;
    double best = 1e9;
    int found = 0;
    for (int i = 0; i < 96 && found < 6; ++i) {
        const double y = rng.range(-0.75, 0.75), a = rng.range(0.0, 2.0 * kPi), r = std::sqrt(1.0 - y * y);
        const dvec3 d(r * std::cos(a), y, r * std::sin(a));
        if (terrain.hasSite() && dot(d, terrain.siteDir()) > 0.9999) continue;
        if (terrain.settlements().under(d)) continue;
        // Nor in the middle of a field or a road: only between them.
        if (const SettlementGround g = terrain.settlements().groundAt(d); g != SettlementGround::Wild && g != SettlementGround::Hedge) continue;
        const double h = terrain.rawHeight(d, kOctaves);
        if ((terrain.hasSea() && h < 0.02) || terrain.nearWater(d, 0.4)) continue;
        double slope = 0;
        for (const auto& [e, n] : {std::pair{60.0, 0.0}, std::pair{-60.0, 0.0}, std::pair{0.0, 60.0}, std::pair{0.0, -60.0}}) {
            const double there = terrain.rawHeight(offsetOnGround(d, e, n, terrain.radiusKm()), kOctaves);
            slope = std::max(slope, std::fabs(there - h));
            if (terrain.hasSea() && there < 0.005) slope = 1e9;
        }
        if (slope >= 1e9) continue;
        ++found;
        if (slope < best) {
            best = slope;
            out = d;
        }
    }
    return found > 0;
}

// `count` nodes round a point, each in its own sector so that no two stand on each other.
void scatter(std::vector<ResourceNode>& out, Rng& rng, ResourceKind kind, uint32_t firstId, int planet, const dvec3& centre, double radiusKm,
             int count, double nearM, double farM) {
    const double turn = rng.range(0.0, 2.0 * kPi);
    for (int i = 0; i < count; ++i) {
        const double a = turn + (i + rng.range(0.2, 0.8)) * 2.0 * kPi / count, r = rng.range(nearM, farM);
        out.push_back({firstId + uint32_t(i), kind, planet, offsetOnGround(centre, r * std::cos(a), r * std::sin(a), radiusKm), rng.next32()});
    }
}

bool dryRock(PlanetType t) { return t == PlanetType::Barren || t == PlanetType::Desert || t == PlanetType::Lava; }

}  // namespace

std::vector<ResourceNode> systemResources(const StarSystem& system, const GalaxyCell& galaxy, const PlanetKey& hub, bool lit) {
    std::vector<ResourceNode> out;
    std::vector<const Planet*> solid;
    const Planet* gate = nullptr;
    for (const Planet& p : system.planets) {
        if (p.gate) gate = &p;
        if (isLandable(p.type)) solid.push_back(&p);
    }

    // The cores lie in two places, on two worlds when the system has them: neither place holds all.
    if (gate && !lit && !solid.empty()) {
        Rng rng(hashCombine(gate->seed, uint64_t(0xC07E)));
        const int total = rng.rangeInt(play::kCoresMin, play::kCoresMax);
        const size_t first = size_t(rng.rangeInt(0, int(solid.size()) - 1));
        int placed = 0;
        dvec3 last;
        int lastPlanet = -1;
        double lastRadiusKm = 1;
        for (size_t i = 0; i < solid.size() * 2 && placed < total; ++i) {
            const Planet& p = *solid[(first + i) % solid.size()];
            dvec3 centre;
            if (!openGround(Terrain(p), rng, centre)) continue;
            const int here = placed == 0 ? total / 2 : total - placed;
            scatter(out, rng, ResourceKind::Core, uint32_t(placed), p.index, centre, p.radiusKm, here, 12.0, 45.0);
            placed += here;
            last = centre;
            lastPlanet = p.index;
            lastRadiusKm = p.radiusKm;
        }
        // The only dry land showed itself once: the rest lies a little further from the same place.
        if (placed > 0 && placed < total)
            scatter(out, rng, ResourceKind::Core, uint32_t(placed), lastPlanet, last, lastRadiusKm, total - placed, 70.0, 110.0);
    }

    for (const Planet* p : solid) {
        Rng rng(hashCombine(p->seed, uint64_t(0x04E5)));
        const Terrain terrain(*p);
        if (dryRock(p->type)) {
            dvec3 centre;
            if (openGround(terrain, rng, centre))
                scatter(out, rng, ResourceKind::Deposit, kFirstDepositId, p->index, centre, p->radiusKm, rng.rangeInt(4, 6), 12.0, 60.0);
        }
        const PlanetKey key{galaxy, system.id, p->index};
        if (p->gate && terrain.hasSite() && classifyPlanet(*p, key == hub).state == SettlementState::Ruins)
            scatter(out, rng, ResourceKind::Debris, kFirstDebris, p->index, terrain.siteDir(), p->radiusKm, rng.rangeInt(4, 6), 45.0, 110.0);
    }
    return out;
}

double jumpFuel(double distanceLy, bool insideSystem) {
    return play::kJumpBase + (insideSystem ? 0.0 : play::kJumpPerLy * std::max(0.0, distanceLy));
}

double moduleCost(uint16_t prefab) {
    // In the order of data/prefabs/build.wxprefab.
    static constexpr double kCosts[kPrefabCount] = {
        10,   // foundation slab
        8,    // solid wall
        8,    // wall with a window
        4,    // pillar
        10,   // roof deck
        10,   // ramp
        30,   // habitat pod
        25,   // watch tower
        40,   // landing pad
        12,   // beacon pylon
        2,    // sign board
        5,    // park planter
    };
    return prefab < kPrefabCount ? kCosts[prefab] : 0.0;
}

double moduleRefund(uint16_t prefab) { return moduleCost(prefab) * play::kRefundShare; }

Hold newHold() { return {play::kTank, 0, 0.0}; }

Hold sane(Hold h, double maxMaterials) {
    h.fuel = std::isfinite(h.fuel) ? clampd(h.fuel, 0.0, play::kTank) : 0.0;
    h.cores = std::clamp(h.cores, 0, play::kCoresHeld);
    h.materials = std::isfinite(h.materials) ? clampd(h.materials, 0.0, std::max(0.0, maxMaterials)) : 0.0;
    return h;
}

}  // namespace wx
