// SQLite-backed persistence and server-side anti-grief validation for discoveries, parcels, structures, and beacons.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "galaxy/universe.h"
#include "net/protocol.h"
#include "world/types.h"

struct sqlite3;

namespace wx::server {

struct PlanetGeometry {
    bool valid = false;
    bool landable = false;
    double radiusKm = 0.0;
    bool hasGateSite = false;
    dvec3 gateSiteDir{0, 0, 1};
};

class WorldStore {
public:
    WorldStore() = default;
    ~WorldStore();
    WorldStore(const WorldStore&) = delete;
    WorldStore& operator=(const WorldStore&) = delete;

    bool open(const std::string& dbPath, uint64_t seed, std::string& error);
    void close();

    uint64_t seed() const { return seed_; }
    static PlanetKey findHubPlanet(uint64_t seed);
    PlanetGeometry resolvePlanet(const PlanetKey& planet);

    bool loadPlanetSnapshot(const PlanetKey& planet, net::PlanetSnapshotMsg& out, std::string& error);

    ActionError claimPlanet(const PlanetKey& planet, const std::string& customName, const std::string& discovererName,
                            uint64_t nowMs, DiscoveryRecord& outRecord, std::string& outMsg);

    ActionError claimParcel(const PlanetKey& planet, uint64_t ownerId, const std::string& ownerName, const std::string& title,
                            const dvec3& anchorDir, double anchorHeightKm, float radiusM, uint32_t flags, uint64_t nowMs,
                            ParcelRecord& outRecord, std::string& outMsg);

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

private:
    bool initSchema(std::string& error);

    sqlite3* db_ = nullptr;
    uint64_t seed_ = kOfficialSeed;
    std::unique_ptr<Universe> universe_;
    std::unordered_map<PlanetKey, PlanetGeometry, PlanetKeyHash> planetCache_;
};

}  // namespace wx::server
