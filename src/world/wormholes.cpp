#include "world/wormholes.h"

#include <cmath>
#include <vector>

#include "core/hash.h"

namespace wx {

namespace {

constexpr int kBlockSize = 4;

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

}  // namespace wx
