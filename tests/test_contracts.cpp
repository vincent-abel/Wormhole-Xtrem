// Tests for courier contracts, credits economy, upgrades, and bijective orbital wormholes + probe detection.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

#include "galaxy/real_stars.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "game/progress.h"
#include "planet/site.h"
#include "scan/probes.h"
#include "test_dirs.h"
#include "world/contracts.h"
#include "world/wormholes.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

namespace {

void testContractsAndEconomy() {
    const Universe universe(42);
    const Galaxy galaxy(universe.home().params);
    const PlanetKey hub = kEarthPlanetKey;

    // Sol system: Earth (planet index 2) is the hub living metropolis.
    const std::vector<Star> solStars = galaxy.generateCell(kSolStarId.cell);
    CHECK(!solStars.empty());
    const StarSystem sol = generateSystem(galaxy, kSolStarId, solStars[0]);
    CHECK(sol.planets.size() >= 3);
    CHECK(isLivingSettlement(sol.planets[2], hub, hub));
    CHECK(!isLivingSettlement(sol.planets[0], { {}, kSolStarId, 0 }, hub));

    // Deterministic contract generation from Earth.
    const std::vector<Contract> c1 = generateSettlementContracts(galaxy, {}, sol, 2, hub, 3);
    const std::vector<Contract> c2 = generateSettlementContracts(galaxy, {}, sol, 2, hub, 3);
    CHECK(!c1.empty() && c1.size() <= 3);
    CHECK(c1.size() == c2.size());
    for (size_t i = 0; i < c1.size(); ++i) {
        CHECK(c1[i].valid());
        CHECK(c1[i].id == c2[i].id);
        CHECK(c1[i].from == hub);
        CHECK(!(c1[i].to == hub));
        CHECK(c1[i].to == c2[i].to);
        CHECK(c1[i].cargo == c2[i].cargo && !c1[i].cargo.empty());
        CHECK(c1[i].reward == c2[i].reward && c1[i].reward >= 100);
        CHECK(c1[i].distanceLy > 0.0);
        CHECK(!c1[i].toName.empty());
    }

    // Non-settlement planet yields no contracts.
    CHECK(generateSettlementContracts(galaxy, {}, sol, 0, hub, 3).empty());

    // Upgrades & capacity helpers.
    ShipUpgrades up;
    CHECK(std::fabs(fuelEfficiencyMultiplier(up) - 1.0) < 1e-9);
    CHECK(std::fabs(maxMaterialsCapacity(up) - play::kMaterialsHeld) < 1e-9);
    CHECK(std::fabs(scanCooldownMultiplier(up) - 1.0) < 1e-9);
    CHECK(upgradeCost(0, kFuelUpgradeBaseCost) == kFuelUpgradeBaseCost);
    CHECK(upgradeCost(ShipUpgrades::kMaxLevel, kFuelUpgradeBaseCost) == -1);

    up.fuelEfficiency = 2;
    up.cargoCapacity = 3;
    up.scannerSpeed = 1;
    CHECK(fuelEfficiencyMultiplier(up) < 0.75);
    CHECK(maxMaterialsCapacity(up) == play::kMaterialsHeld + 150.0);
    CHECK(scanCooldownMultiplier(up) < 0.90);

    // Progress persistence for credits, upgrades, active contract, and wormhole scan locks.
    const std::string dir = (testDirectory("contracts") / "save").string();
    std::filesystem::remove_all(dir);
    const std::string path = dir + "/progress.txt";
    {
        Progress p;
        p.useFile(path);
        p.follow(42, hub);
        p.here().credits = 12345;
        p.here().upgrades = up;
        p.here().hold.materials = 275.0;   // exceeds base 200, valid with cargoCapacity = 3
        p.here().activeContract = c1[0];
        p.here().locks[size_t(ScanScale::System)].push_back(
            {PlanetKey{{}, kSolStarId, -1}, SignatureCategory::Wormhole, 100, dvec3(2.0, 0.5, -1.0), 0.0});
        p.touch();
        std::string err;
        CHECK(p.save(err, 1000));
    }
    {
        Progress p;
        p.useFile(path);
        p.follow(42, hub);
        CHECK(p.here().credits == 12345);
        CHECK(p.here().upgrades.fuelEfficiency == 2);
        CHECK(p.here().upgrades.cargoCapacity == 3);
        CHECK(p.here().upgrades.scannerSpeed == 1);
        CHECK(std::fabs(p.here().hold.materials - 275.0) < 1e-6);
        CHECK(p.here().activeContract.has_value());
        CHECK(p.here().activeContract->id == c1[0].id);
        CHECK(p.here().activeContract->to == c1[0].to);
        CHECK(p.here().activeContract->cargo == c1[0].cargo);
        CHECK(p.here().activeContract->reward == c1[0].reward);
        const auto& locks = p.here().locks[size_t(ScanScale::System)];
        CHECK(locks.size() == 1 && locks[0].category == SignatureCategory::Wormhole && locks[0].lock == 100);
    }
    std::filesystem::remove_all(dir);
}

void testOrbitalWormholes() {
    const Universe universe(42);
    const Galaxy galaxy(universe.home().params);

    int checkedSystems = 0;
    int wormholeCount = 0;
    for (int dz = -8; dz <= 8; ++dz) {
        for (int dy = -2; dy <= 2; ++dy) {
            for (int dx = -8; dx <= 8; ++dx) {
                const CellKey cell{1, kSolStarId.cell.x + dx, kSolStarId.cell.y + dy, kSolStarId.cell.z + dz};
                if (!galaxy.cellInsideGalaxy(cell)) continue;
                const std::vector<Star> stars = galaxy.generateCell(cell);
                if (stars.empty()) continue;
                ++checkedSystems;
                const StarId id{cell, 0};
                const auto whA = orbitalWormholeOf(galaxy, id, stars[0]);
                if (!whA) continue;
                ++wormholeCount;

                CHECK(!(whA->destStar == id));
                CHECK(whA->orbitAu >= 1.8 && whA->orbitAu <= 4.5);
                CHECK(whA->radiusKm > 0.0);
                CHECK(!whA->destName.empty());

                // Bijective pairing check: destination must pair back to `id`.
                const std::vector<Star> destStars = galaxy.generateCell(whA->destStar.cell);
                CHECK(whA->destStar.index < destStars.size());
                const StarSystem sysB = generateSystem(galaxy, whA->destStar, destStars[whA->destStar.index]);
                CHECK(sysB.wormhole.has_value());
                CHECK(sysB.wormhole->destStar == id);
                CHECK(length(sysB.wormhole->posKm - whA->destPosKm) < 1e-9);
                CHECK(length(sysB.wormhole->destPosKm - whA->posKm) < 1e-9);

                // Probe detection check on the first wormhole found.
                if (wormholeCount == 1) {
                    const StarSystem sysA = generateSystem(galaxy, id, stars[0]);
                    const std::vector<Signature> sigs = systemSignatures(sysA, {}, kEarthPlanetKey);
                    bool foundWhSig = false;
                    Signature whSig;
                    for (const Signature& s : sigs) {
                        if (s.category == SignatureCategory::Wormhole) {
                            foundWhSig = true;
                            whSig = s;
                        }
                    }
                    CHECK(foundWhSig);
                    CHECK(whSig.kind == SignatureKind::Wormhole);
                    CHECK(whSig.band == SignalBand::Gravitic);
                    CHECK(whSig.place == whA->destName);

                    ProbeScanner scanner;
                    const int lastStep = scanStepCount(ScanScale::System) - 1;
                    const std::vector<ScanResult> res = scanner.scan({Formation::Pinpoint8, whSig.pos, lastStep}, ScanScale::System, sigs);
                    bool locked = false;
                    for (const ScanResult& r : res) {
                        if (r.sig.category == SignatureCategory::Wormhole) {
                            CHECK(r.lockPct == 100);
                            const std::string lbl = scanResultLabel(r, {});
                            CHECK(lbl.find("Stable wormhole") != std::string::npos);
                            CHECK(lbl.find(whA->destName) != std::string::npos);
                            locked = true;
                        }
                    }
                    CHECK(locked);
                }
            }
        }
    }
    std::printf("wormholes: checked %d systems, found %d paired wormholes\n", checkedSystems, wormholeCount);
    CHECK(wormholeCount >= 3);
    CHECK(wormholeCount < checkedSystems / 10);   // rare
}

}  // namespace

int main() {
    testContractsAndEconomy();
    testOrbitalWormholes();
    if (failures == 0) std::printf("OK\n");
    return failures == 0 ? 0 : 1;
}
