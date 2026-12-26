// What a pilot has gathered and changed, kept from one session to the next: what the ship holds, what its
// probes locked and what he left of a deposit, and,
// for the universes played alone, the gates lit, the resources taken, the worlds named and the
// bases built. On a
// server the gates, the resources and the names are the server's; the hold stays the pilot's.
//
// One small text file beside the save holds every universe, one named value per line. A line that is
// not understood is skipped, so that an older game still reads the file of a newer one.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "scan/probes.h"
#include "world/contracts.h"
#include "world/gate_state.h"
#include "world/quest.h"
#include "world/resources.h"
#include "world/trade.h"
#include "world/types.h"

namespace wx {

// What a pilot playing alone claimed and built on one world.
struct WorldBase {
    std::vector<ParcelRecord> parcels;
    std::vector<StructureRecord> structures;
};

// Everything kept of one universe.
struct UniverseProgress {
    Hold hold = newHold();
    int64_t credits = 0;
    std::optional<Contract> activeContract;
    ShipUpgrades upgrades;
    WorldLedger world;         // played alone
    std::unordered_map<PlanetKey, DiscoveryRecord, PlanetKeyHash> names;
    std::unordered_map<PlanetKey, WorldBase, PlanetKeyHash> bases;
    NodeNotes notes;                         // of what lies on the ground
    std::array<std::vector<ScanLock>, 2> locks;   // of the probes, by ScanScale
    FindEarthQuest findEarth;                // "Find Earth" long-term quest state
    TradeState trade;                        // trade cargo hold & visited market states
};

class Progress {
public:
    // Where it is kept; empty: nowhere (a scripted run). Reads what is there.
    void useFile(const std::string& path);
    // The universe being played: made when it is new, with a full tank. `hub`: its first world.
    void follow(uint64_t seed, const PlanetKey& hub);
    uint64_t seed() const { return seed_; }

    UniverseProgress& here() { return universes_[seed_]; }
    const UniverseProgress& here() const;

    // Something changed that must not be lost: written at the next save().
    void touch() { dirty_ = true; }
    // Writes the file if anything changed. False, with `error`, when it cannot be written.
    bool save(std::string& error, uint64_t now);

    // The name given to a world played alone: the first one stays.
    const DiscoveryRecord* name(const PlanetKey& world) const;
    bool giveName(const DiscoveryRecord& discovery);

private:
    void read();

    std::string path_;
    uint64_t seed_ = 0;
    bool dirty_ = false;
    std::map<uint64_t, UniverseProgress> universes_;   // in order, so that the file is always written alike
};

std::string defaultProgressPath();      // progress.txt beside the saved position

}  // namespace wx
