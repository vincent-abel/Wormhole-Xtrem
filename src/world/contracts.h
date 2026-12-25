// Courier contracts between living settlements (Outpost / Metropolis) and the credits economy:
// deterministic contract generation, ship utility upgrades, and settlement market prices.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "world/types.h"

namespace wx {

struct Contract {
    uint64_t id = 0;
    PlanetKey from;
    PlanetKey to;
    std::string fromName;
    std::string toName;
    std::string cargo;
    double distanceLy = 0.0;
    int64_t reward = 0;

    bool valid() const { return id != 0; }
};

struct ShipUpgrades {
    static constexpr int kMaxLevel = 3;
    int fuelEfficiency = 0;   // reduces jump fuel cost
    int cargoCapacity = 0;    // increases max materials held
    int scannerSpeed = 0;     // reduces probe scan cooldown
};

inline constexpr int64_t kMaterialsPackCost = 120;
inline constexpr double kMaterialsPackAmount = 50.0;
inline constexpr int64_t kEnergyCoreCost = 500;
inline constexpr int64_t kFuelUpgradeBaseCost = 400;
inline constexpr int64_t kCargoUpgradeBaseCost = 350;
inline constexpr int64_t kScannerUpgradeBaseCost = 300;

ShipUpgrades saneUpgrades(ShipUpgrades u);
double fuelEfficiencyMultiplier(const ShipUpgrades& u);
double maxMaterialsCapacity(const ShipUpgrades& u);
double scanCooldownMultiplier(const ShipUpgrades& u);
int64_t upgradeCost(int currentLevel, int64_t baseCost);   // -1 when already at max level

// True when `planet` has a living Outpost or Metropolis settlement.
bool isLivingSettlement(const Planet& planet, const PlanetKey& key, const PlanetKey& hub);

// Deterministically generates up to `count` courier delivery contracts from `originSys`/`originPlanet`
// to other living settlements in the same galaxy. Returns empty if origin is not a living settlement.
std::vector<Contract> generateSettlementContracts(const Galaxy& galaxy, const GalaxyCell& galaxyCell,
                                                  const StarSystem& originSys, int originPlanet,
                                                  const PlanetKey& hub, int count = 3);

}  // namespace wx
