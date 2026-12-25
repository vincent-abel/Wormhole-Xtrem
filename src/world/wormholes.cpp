#include "world/wormholes.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/hash.h"
#include "galaxy/real_stars.h"
#include "galaxy/spin.h"
#include "galaxy/system.h"
#include "planet/civilization.h"
#include "planet/terrain.h"

namespace wx {

namespace {

constexpr int kBlockSize = 4;
constexpr int kCityBlockXZ = 6;
constexpr int kCityBlockY = 3;

int floorDiv(int a, int b) {
    return a >= 0 ? (a / b) : ((a - b + 1) / b);
}

struct BlockKey {
    int x = 0, y = 0, z = 0;
    bool operator==(const BlockKey& o) const { return x == o.x && y == o.y && z == o.z; }
};

BlockKey blockOf(const CellKey& c) {
    return {floorDiv(c.x, kBlockSize), floorDiv(c.y, kBlockSize), floorDiv(c.z, kBlockSize)};
}

// Fixed-point-free involution on block coordinates.
BlockKey pairBlock(const BlockKey& b) {
    return {b.x ^ 1, b.y ^ 2, b.z ^ 1};
}

BlockKey cityBlockOf(const CellKey& c) {
    return {floorDiv(c.x, kCityBlockXZ), floorDiv(c.y, kCityBlockY), floorDiv(c.z, kCityBlockXZ)};
}

// Fixed-point-free involution on city-wormhole blocks, keeping the same galactic latitude
// so paired advanced metropolises remain well inside the galactic disk.
BlockKey pairCityBlock(const BlockKey& b) {
    return {b.x ^ 2, b.y, b.z ^ 1};
}

CellKey blockWormholeCell(uint64_t galaxySeed, const BlockKey& b) {
    Rng rng(hashCombine(galaxySeed, uint64_t(b.x), uint64_t(b.y), uint64_t(b.z), 0x57484F4Cull));
    return CellKey{
        1,
        b.x * kBlockSize + rng.rangeInt(0, kBlockSize - 1),
        b.y * kBlockSize + rng.rangeInt(0, kBlockSize - 1),
        b.z * kBlockSize + rng.rangeInt(0, kBlockSize - 1),
    };
}

void wormholeLocalOrbit(uint64_t galaxySeed, const CellKey& cell, double& orbitAu, dvec3& posKm) {
    Rng rng(hashCombine(galaxySeed, CellKeyHash{}(cell), 0x5748504Full));
    orbitAu = rng.range(1.8, 4.5);
    const double phase = rng.range(0.0, 2.0 * kPi);
    const double incl = (rng.uniform() < 0.5 ? 1.0 : -1.0) * rng.range(0.25, 0.65);
    const double r = orbitAu * kAuKm;
    posKm = {
        r * std::cos(phase) * std::cos(incl),
        r * std::sin(incl),
        r * std::sin(phase) * std::cos(incl),
    };
}

bool validEndpoint(const Galaxy& galaxy, const CellKey& cell, StarId& outId, Star& outStar) {
    if (cell.level != 1 || !galaxy.cellInsideGalaxy(cell)) return false;
    const std::vector<Star> stars = galaxy.generateCell(cell);
    if (stars.empty()) return false;
    const StarId id{cell, 0};
    if (galaxy.isCentralBlackHole(id)) return false;
    const StarInfo info = galaxy.describe(id, stars[0]);
    if (info.cls == StarClass::BlackHole) return false;
    outId = id;
    outStar = stars[0];
    return true;
}

bool isEligibleCityHost(const Galaxy& galaxy, const StarId& id, const Planet& p) {
    if (!isLandable(p.type) || !p.city) return false;
    const bool isHub = galaxy.params().isMilkyWay && id == kSolStarId && p.index == 2;
    const CivilizationProfile prof = classifyPlanet(p, isHub);
    return prof.era == CivilizationEra::SciFi && prof.state == SettlementState::Metropolis;
}

const Planet* findEligiblePlanet(const Galaxy& galaxy, const StarId& id, const std::vector<Planet>& planets) {
    for (const Planet& p : planets) {
        if (isEligibleCityHost(galaxy, id, p)) return &p;
    }
    return nullptr;
}

bool findCanonicalCityHost(const Galaxy& galaxy, const BlockKey& blk, StarId& outId, Star& outStar, Planet& outPlanet) {
    // In the Milky Way, Earth/Sol is always the canonical hub of its block.
    if (galaxy.params().isMilkyWay && cityBlockOf(kSolStarId.cell) == blk) {
        StarId solId;
        Star solStar;
        if (validEndpoint(galaxy, kSolStarId.cell, solId, solStar) && !orbitalWormholeOf(galaxy, solId, solStar)) {
            const StarSystem sol = generateSystem(galaxy, solId, solStar, false);
            if (const Planet* earth = findEligiblePlanet(galaxy, solId, sol.planets)) {
                outId = solId;
                outStar = solStar;
                outPlanet = *earth;
                return true;
            }
        }
    }

    for (int dy = 0; dy < kCityBlockY; ++dy) {
        for (int dz = 0; dz < kCityBlockXZ; ++dz) {
            for (int dx = 0; dx < kCityBlockXZ; ++dx) {
                const CellKey cell{1, blk.x * kCityBlockXZ + dx, blk.y * kCityBlockY + dy, blk.z * kCityBlockXZ + dz};
                StarId candId;
                Star candStar;
                if (!validEndpoint(galaxy, cell, candId, candStar)) continue;
                if (orbitalWormholeOf(galaxy, candId, candStar)) continue;
                const StarSystem sys = generateSystem(galaxy, candId, candStar, false);
                if (const Planet* host = findEligiblePlanet(galaxy, candId, sys.planets)) {
                    outId = candId;
                    outStar = candStar;
                    outPlanet = *host;
                    return true;
                }
            }
        }
    }
    return false;
}

OrbitalWormhole buildCityWormhole(const Planet& hostPlanet, const StarId& destId, const Star& destStar, const Planet& destPlanet) {
    OrbitalWormhole wh;
    wh.cityOrbital = true;
    wh.hostPlanet = hostPlanet.index;
    wh.destPlanet = destPlanet.index;
    wh.localOffsetKm = cityWormholeBodyOffsetKm(hostPlanet);
    wh.posKm = bodyToSystemKm(hostPlanet, 0.0, wh.localOffsetKm);
    wh.orbitAu = length(wh.posKm) / kAuKm;
    wh.radiusKm = std::max(hostPlanet.radiusKm * 0.22, 900.0);
    wh.destStar = destId;
    wh.destStarPos = Galaxy::starPosition(destId.cell, destStar);
    wh.destPosKm = bodyToSystemKm(destPlanet, 0.0, cityWormholeBodyOffsetKm(destPlanet));
    wh.destName = (destPlanet.name == "Earth") ? "Earth (Sol)" : destPlanet.name;
    return wh;
}

}  // namespace

std::optional<OrbitalWormhole> orbitalWormholeOf(const Galaxy& galaxy, const StarId& id, const Star& star) {
    if (id.cell.level != 1 || id.index != 0) return std::nullopt;
    if (galaxy.isCentralBlackHole(id)) return std::nullopt;
    if (galaxy.describe(id, star).cls == StarClass::BlackHole) return std::nullopt;

    const BlockKey blk = blockOf(id.cell);
    if (!(blockWormholeCell(galaxy.seed(), blk) == id.cell)) return std::nullopt;

    const BlockKey otherBlk = pairBlock(blk);
    const CellKey otherCell = blockWormholeCell(galaxy.seed(), otherBlk);

    StarId otherId;
    Star otherStar;
    if (!validEndpoint(galaxy, otherCell, otherId, otherStar)) return std::nullopt;

    OrbitalWormhole wh;
    wormholeLocalOrbit(galaxy.seed(), id.cell, wh.orbitAu, wh.posKm);
    wh.radiusKm = 2500.0;
    wh.destStar = otherId;
    wh.destStarPos = Galaxy::starPosition(otherCell, otherStar);
    double dummyAu = 0.0;
    wormholeLocalOrbit(galaxy.seed(), otherCell, dummyAu, wh.destPosKm);
    wh.destName = galaxy.starName(otherId);
    return wh;
}

dvec3 cityWormholeBodyOffsetKm(const Planet& planet) {
    const Terrain terrain(planet);
    const dvec3 up = terrain.siteDir();
    const dvec3 north = terrain.siteNorth();
    const dvec3 east = terrain.siteEast();
    // Framed high in the sky down the main city avenue, ~20 degrees above the horizon from the plaza,
    // and ~1.7 planetary radii above the surface so ships can approach and traverse cleanly in orbit.
    const dvec3 horiz = normalize(north * 0.95 + east * 0.28);
    constexpr double kElevationRad = 0.35;
    const dvec3 skyDir = normalize(up * std::sin(kElevationRad) + horiz * std::cos(kElevationRad));
    const double distFromCityKm = planet.radiusKm * 2.2;
    return up * planet.radiusKm + skyDir * distFromCityKm;
}

std::optional<OrbitalWormhole> cityOrbitalWormholeOf(const Galaxy& galaxy, const StarId& id, const std::vector<Planet>& planets) {
    if (id.cell.level != 1 || id.index != 0) return std::nullopt;
    if (galaxy.isCentralBlackHole(id)) return std::nullopt;

    // Fast path: skip the ~97.5% of systems that have no Sci-Fi Metropolis gate world.
    const Planet* host = findEligiblePlanet(galaxy, id, planets);
    if (!host) return std::nullopt;

    const BlockKey blk = cityBlockOf(id.cell);
    StarId canonId;
    Star canonStar;
    Planet canonPlanet;
    if (!findCanonicalCityHost(galaxy, blk, canonId, canonStar, canonPlanet)) return std::nullopt;
    if (!(canonId == id) || canonPlanet.index != host->index) return std::nullopt;

    const BlockKey otherBlk = pairCityBlock(blk);
    StarId destId;
    Star destStar;
    Planet destPlanet;
    if (!findCanonicalCityHost(galaxy, otherBlk, destId, destStar, destPlanet)) return std::nullopt;

    return buildCityWormhole(*host, destId, destStar, destPlanet);
}

std::optional<OrbitalWormhole> cityOrbitalWormholeForPlanet(const Galaxy& galaxy, const StarId& id, const Planet& planet) {
    if (!isLandable(planet.type) || !planet.city) return std::nullopt;
    const BlockKey blk = cityBlockOf(id.cell);
    const BlockKey otherBlk = pairCityBlock(blk);
    StarId destId;
    Star destStar;
    Planet destPlanet;
    if (findCanonicalCityHost(galaxy, otherBlk, destId, destStar, destPlanet) && !(destId == id)) {
        return buildCityWormhole(planet, destId, destStar, destPlanet);
    }
    // Fallback: search adjacent blocks if the paired block is outside the galactic rim.
    for (int dz = -2; dz <= 2; ++dz) {
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx == 0 && dz == 0) continue;
            const BlockKey cand{blk.x + dx, blk.y, blk.z + dz};
            if (findCanonicalCityHost(galaxy, cand, destId, destStar, destPlanet) && !(destId == id)) {
                return buildCityWormhole(planet, destId, destStar, destPlanet);
            }
        }
    }
    return std::nullopt;
}

}  // namespace wx
