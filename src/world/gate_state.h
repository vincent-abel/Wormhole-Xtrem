// Which gates are lit. One in a hundred is when a universe begins, drawn from its seed, and the hub's
// always; the others are dormant until travellers set energy cores in them. What the travellers have
// changed is kept in a WorldLedger: the server's, the same for everyone on it, or the pilot's own
// when he plays alone.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "world/types.h"

namespace wx {

// Whether a gate is lit before anyone has touched it.
bool gateLitAtStart(uint64_t seed, const PlanetKey& gate, const PlanetKey& hub);

// A gate someone has set a core in.
struct GateRecord {
    PlanetKey gate;
    int cores = 0;             // set so far
    std::string litBy;         // who set the last one; empty while it is dormant
    uint64_t litAt = 0;        // unix seconds
    bool lit() const { return !litBy.empty(); }
};

// A core or a deposit that was taken: which one of its world (see world/resources.h), and when.
struct TakenRecord {
    PlanetKey planet;
    uint32_t resource = 0;
    uint64_t at = 0;           // unix seconds
    bool operator==(const TakenRecord& o) const { return planet == o.planet && resource == o.resource; }
};

enum class InstallResult { Installed, Lit, AlreadyLit };

class WorldLedger {
public:
    void begin(uint64_t seed, const PlanetKey& hub);       // forgets everything: another universe, or another server

    bool lit(const PlanetKey& gate) const;
    int coresSet(const PlanetKey& gate) const;              // 0..kCoresPerGate; all of them when it is lit
    const GateRecord* record(const PlanetKey& gate) const;  // null when nobody touched it
    // One core set by `who`; the last one lights the gate.
    InstallResult install(const PlanetKey& gate, const std::string& who, uint64_t now);

    // Whether a resource is gone at that time; it comes back a day after it was taken.
    bool taken(const PlanetKey& planet, uint32_t resource, uint64_t now) const;
    // Takes it: false when someone already has.
    bool take(const PlanetKey& planet, uint32_t resource, uint64_t now);

    // What is kept, and put back as it was (a file, a message of the server).
    void put(const GateRecord& gate);
    void put(const TakenRecord& taken);
    std::vector<GateRecord> gates() const;
    std::vector<TakenRecord> takenNow(uint64_t now) const;  // those that have come back are left out

private:
    struct Place {
        PlanetKey planet;
        uint32_t resource = 0;
        bool operator==(const Place& o) const { return planet == o.planet && resource == o.resource; }
    };
    struct PlaceHash {
        size_t operator()(const Place& p) const { return size_t(hashCombine(uint64_t(PlanetKeyHash{}(p.planet)), uint64_t(p.resource))); }
    };
    uint64_t seed_ = 0;
    PlanetKey hub_;
    std::unordered_map<PlanetKey, GateRecord, PlanetKeyHash> gates_;
    std::unordered_map<Place, uint64_t, PlaceHash> taken_;
};

// The name a pilot gives a world, as it is kept: letters, digits, spaces and hyphens, no double or
// outer space, at most kWorldNameMax characters. Empty when nothing is left of it.
std::string cleanWorldName(const std::string& typed);

}  // namespace wx
