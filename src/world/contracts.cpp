#include "world/contracts.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "planet/civilization.h"
#include "planet/site.h"
#include "world/gameplay.h"

namespace wx {

namespace {

constexpr const char* kCargoNames[] = {
    "Medical supplies",
    "Encrypted data core",
    "Survey instruments",
    "Diplomatic pouch",
    "Refined isotopes",
    "Atmospheric filters",
    "Seed vault",
    "Cryo samples",
    "Reactor spares",
    "Navigation charts",
};
constexpr int kCargoCount = int(sizeof kCargoNames / sizeof kCargoNames[0]);

}  // namespace

ShipUpgrades saneUpgrades(ShipUpgrades u) {
    u.fuelEfficiency = std::clamp(u.fuelEfficiency, 0, ShipUpgrades::kMaxLevel);
    u.cargoCapacity = std::clamp(u.cargoCapacity, 0, ShipUpgrades::kMaxLevel);
    u.scannerSpeed = std::clamp(u.scannerSpeed, 0, ShipUpgrades::kMaxLevel);
    return u;
}

double fuelEfficiencyMultiplier(const ShipUpgrades& u) {
    const int lvl = std::clamp(u.fuelEfficiency, 0, ShipUpgrades::kMaxLevel);
    return 1.0 - 0.15 * double(lvl);
}

double maxMaterialsCapacity(const ShipUpgrades& u) {
    const int lvl = std::clamp(u.cargoCapacity, 0, ShipUpgrades::kMaxLevel);
    return play::kMaterialsHeld + 50.0 * double(lvl);
}

double scanCooldownMultiplier(const ShipUpgrades& u) {
    const int lvl = std::clamp(u.scannerSpeed, 0, ShipUpgrades::kMaxLevel);
    return 1.0 - 0.15 * double(lvl);
}

int64_t upgradeCost(int currentLevel, int64_t baseCost) {
    if (currentLevel < 0 || currentLevel >= ShipUpgrades::kMaxLevel) return -1;
    return baseCost * int64_t(currentLevel + 1) * int64_t(currentLevel + 1);
}

bool isLivingSettlement(const Planet& planet, const PlanetKey& key, const PlanetKey& hub) {
    if (!planet.gate || !planet.city) return false;
    const SettlementState st = classifyPlanet(planet, key == hub).state;
    return st == SettlementState::Outpost || st == SettlementState::Metropolis;
}

std::vector<Contract> generateSettlementContracts(const Galaxy& galaxy, const GalaxyCell& galaxyCell,
                                                  const StarSystem& originSys, int originPlanet,
                                                  const PlanetKey& hub, int count) {
    std::vector<Contract> out;
    if (count <= 0 || originPlanet < 0 || originPlanet >= int(originSys.planets.size())) return out;
    const Planet& origP = originSys.planets[size_t(originPlanet)];
    const PlanetKey origKey{galaxyCell, originSys.id, originPlanet};
    if (!isLivingSettlement(origP, origKey, hub)) return out;

    Rng rng(hashCombine(galaxy.seed(), GalaxyCellHash{}(galaxyCell),
                        CellKeyHash{}(originSys.id.cell), uint64_t(originPlanet), 0xC0474A43ull));

    // Probe nearby level-1 cells for other living settlements.
    struct Candidate {
        PlanetKey key;
        std::string name;
        double distLy = 0.0;
        bool metropolis = false;
    };
    std::vector<Candidate> candidates;
    const CellKey base = originSys.id.cell;
    constexpr int kRadius = 4;
    std::vector<CellKey> cells;
    cells.reserve(size_t((2 * kRadius + 1) * (2 * kRadius + 1) * (2 * kRadius + 1)));
    for (int dz = -kRadius; dz <= kRadius; ++dz) {
        for (int dy = -kRadius; dy <= kRadius; ++dy) {
            for (int dx = -kRadius; dx <= kRadius; ++dx) {
                if (dx == 0 && dy == 0 && dz == 0) continue;
                cells.push_back(CellKey{1, base.x + dx, base.y + dy, base.z + dz});
            }
        }
    }
    // Deterministically shuffle cell order so we don't always pick the same corner.
    for (size_t i = cells.size(); i > 1; --i) {
        const size_t j = size_t(rng.rangeInt(0, int(i - 1)));
        std::swap(cells[i - 1], cells[j]);
    }

    for (const CellKey& cell : cells) {
        if (int(candidates.size()) >= count * 3) break;
        GateWorld gw;
        if (!gateWorldOfCell(galaxy, cell, gw)) continue;
        const StarSystem destSys = generateSystem(galaxy, gw.star, gw.starData);
        if (gw.planet < 0 || gw.planet >= int(destSys.planets.size())) continue;
        const Planet& destP = destSys.planets[size_t(gw.planet)];
        const PlanetKey destKey{galaxyCell, gw.star, gw.planet};
        if (destKey == origKey) continue;
        if (!isLivingSettlement(destP, destKey, hub)) continue;
        const SettlementState st = classifyPlanet(destP, destKey == hub).state;
        const double dist = length(destSys.starPos - originSys.starPos);
        candidates.push_back({destKey, destP.name, dist, st == SettlementState::Metropolis});
    }

    for (int i = 0; i < count && i < int(candidates.size()); ++i) {
        const Candidate& c = candidates[size_t(i)];
        Contract ct;
        ct.id = hashCombine(PlanetKeyHash{}(origKey), PlanetKeyHash{}(c.key), uint64_t(i + 1));
        if (ct.id == 0) ct.id = 1;
        ct.from = origKey;
        ct.to = c.key;
        ct.fromName = origP.name;
        ct.toName = c.name;
        ct.cargo = kCargoNames[rng.rangeInt(0, kCargoCount - 1)];
        ct.distanceLy = c.distLy;
        ct.reward = 100 + int64_t(std::llround(c.distLy * 2.5)) + (c.metropolis ? 50 : 0);
        out.push_back(std::move(ct));
    }
    return out;
}

}  // namespace wx
