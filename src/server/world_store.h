// SQLite-backed persistence and server-side anti-grief validation for discoveries, parcels, structures, beacons,
// and for the gates lit and the resources taken, whose rules are those of a WorldLedger (world/gate_state.h).
#pragma once
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "galaxy/system.h"
#include "galaxy/universe.h"
#include "net/protocol.h"
#include "world/gate_state.h"
#include "world/trade.h"
#include "world/types.h"

struct sqlite3;

namespace wx::server {

struct PlanetGeometry {
    bool valid = false;
    bool landable = false;
    double radiusKm = 0.0;
    bool hasGateSite = false;
    dvec3 gateSiteDir{0, 0, 1};
    bool hasGate = false;
};

class WorldStore {
public:
    WorldStore() = default;
    ~WorldStore();
    WorldStore(const WorldStore&) = delete;
    WorldStore& operator=(const WorldStore&) = delete;

    bool open(const std::string& dbPath, uint64_t seed, std::string& error);
    void close();

    static constexpr size_t kMaxPlanetCacheEntries = 16384;

    uint64_t seed() const { return seed_; }
    const PlanetKey& hub() const { return hub_; }      // findHubPlanet() of its seed
    static PlanetKey findHubPlanet(uint64_t seed);
    PlanetGeometry resolvePlanet(const PlanetKey& planet);
    size_t planetCacheSize() const { return planetCache_.size(); }
    void setMaxPlanetCacheEntries(size_t maxEntries);

    // The name of a world and who gave it, when someone did. False, with `error`, when it cannot be read.
    bool findDiscovery(const PlanetKey& planet, std::optional<DiscoveryRecord>& out, std::string& error);
    bool loadPlanetSnapshot(const PlanetKey& planet, net::PlanetSnapshotMsg& out, std::string& error);

    // The first name given stays; it is kept as cleanWorldName() makes it. Sol's planets have theirs.
    ActionError claimPlanet(const PlanetKey& planet, const std::string& customName, const std::string& discovererName,
                            uint64_t nowMs, DiscoveryRecord& outRecord, std::string& outMsg);

    ActionError claimParcel(const PlanetKey& planet, uint64_t ownerId, const std::string& ownerName, const std::string& title,
                            const dvec3& anchorDir, double anchorHeightKm, float radiusM, uint32_t flags, uint64_t nowMs,
                            ParcelRecord& outRecord, std::string& outMsg, uint8_t style = 0);

    ActionError setParcelStyle(const PlanetKey& planet, uint64_t requesterId, ParcelId parcelId, uint8_t style,
                               std::string& outMsg);

    ActionError placeStructure(const PlanetKey& planet, uint64_t requesterId, const StructureRecord& req,
                               StructureRecord& outRecord, std::string& outMsg);

    ActionError removeStructure(const PlanetKey& planet, uint64_t requesterId, StructureId structureId,
                                ParcelId& outParcelId, std::string& outMsg);

    std::vector<BeaconRecord> listBeacons(uint32_t maxEntries);
    // Lists a world found with the probes as a beacon of the directory, named after what it is. The
    // world must exist and give a signature (scan/probes.h); the first discoverer keeps the entry.
    ActionError publishScan(const PlanetKey& planet, const PlanetKey& hub, const std::string& discovererName, BeaconRecord& outRecord,
                            std::string& outMsg);
    void incrementBeaconVisit(const PlanetKey& planet);

    // What travellers have changed: read when the database opens, and written to it with each change.
    // Times are in unix seconds.
    const WorldLedger& ledger() const { return ledger_; }
    // A core set in the gate of a world; AlreadyExists when the gate is lit.
    ActionError installCore(const PlanetKey& gate, const std::string& who, uint64_t now, GateRecord& outRecord, std::string& outMsg);
    // A resource picked up: it must lie on that world (world/resources.h); AlreadyExists while it is taken.
    ActionError takeResource(const PlanetKey& planet, uint32_t resource, const std::string& who, uint64_t now, TakenRecord& outRecord,
                             std::string& outMsg);
    // Forgets the resources that have come back.
    void purgeTaken(uint64_t now);
    // Who named the most worlds and lit the most gates, the first one first.
    std::vector<DiscovererRecord> leaderboard(uint32_t maxEntries);

    // Shared multiplayer commodity market for a planet's living settlement or player outpost.
    // Applies time-based mean reversion on read and persists bounded supply/demand shifts on trade.
    ActionError loadMarketSnapshot(const PlanetKey& planet, uint64_t nowSec, net::MarketSnapshotMsg& out,
                                   std::string& outMsg);
    ActionError executeMarketTrade(const PlanetKey& planet, uint8_t commodityId, int32_t quantity, bool isBuy,
                                   const std::string& traderName, uint64_t nowSec, net::MarketUpdateMsg& outUpdate,
                                   int64_t& outUnitPrice, std::string& outMsg);

private:
    bool initSchema(std::string& error);
    bool loadLedger(std::string& error);
    // The system of a world, made again from the seed; false when there is none or it has no such planet.
    bool systemOf(const PlanetKey& planet, StarSystem& out);
    bool resourceExists(const PlanetKey& planet, uint32_t resource);
    bool resolvePlanetMarket(const PlanetKey& planet, MarketProfile& outProfile, int& outModules,
                             std::string& outName, std::string& error);
    ActionError loadMarketState(const PlanetKey& planet, uint64_t nowSec, MarketState& out, std::string& outMsg);

    sqlite3* db_ = nullptr;
    uint64_t seed_ = kOfficialSeed;
    std::unique_ptr<Universe> universe_;
    size_t maxPlanetCacheEntries_ = kMaxPlanetCacheEntries;
    std::list<PlanetKey> planetCacheLru_;
    std::unordered_map<PlanetKey, std::pair<PlanetGeometry, std::list<PlanetKey>::iterator>, PlanetKeyHash> planetCache_;
    // What lies in a system, under its key with planet -1: the planet and the id of each resource.
    std::unordered_map<PlanetKey, std::vector<std::pair<int, uint32_t>>, PlanetKeyHash> resourceCache_;
    PlanetKey hub_;
    WorldLedger ledger_;
};

}  // namespace wx::server
