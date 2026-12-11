// What lies on the ground of the current system for the pilot to take (world/resources.h): the energy
// cores he picks up, the deposits and the debris he mines. Where they are, which are gone, which he
// has located, what is in his reach and what the Interact key does there.
//
// The module keeps its own state. What it needs of the game comes in two ways: where the pilot is,
// given with each call (GatherSituation), and a few questions and requests (GatherHost). It knows
// nothing of graphics: the game draws nodes() and markers().
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "audio/synth.h"
#include "core/math.h"
#include "galaxy/system.h"
#include "game/scanner.h"
#include "game/settings.h"
#include "world/resources.h"
#include "world/types.h"

namespace wx {

// Where the pilot is and what he does, as gathering needs to know it.
struct GatherSituation {
    bool rules = false;                  // false in a scripted view: nothing lies on the ground
    uint64_t seed = 0;                   // of the universe
    GalaxyCell galaxy;
    const StarSystem* system = nullptr;  // the system the ship is in; null between the stars
    PlanetKey hub;                       // the world new players start on
    int nearPlanet = -1;
    dvec3 pilotKm;                       // his feet, or his ship, from the centre of that planet in its own turning frame
    bool handsFree = false;              // on foot, with no console, chat or build mode open
    bool holding = false;                // the Interact key is down
    double otherM = 1e300;               // how far the nearest other thing Interact would use is (ship, console)
    uint64_t now = 0;                    // unix seconds
};

// Where a node stands on the ground.
struct GroundSpot {
    dvec3 dir;                 // unit vector from the planet's centre, in its own turning frame
    double groundKm = 0;       // distance of the ground from the centre there
    dvec3 normal;              // of the ground, in the same frame
};

struct GroundNode {
    ResourceNode node;
    GroundSpot spot;
    int cluster = 0;           // nodes of a kind that lie together have the same
    double sizeM = 0.5;        // radius on the ground
    double left = 0;           // of a deposit, in units
    bool gone = false;         // taken, and not back yet
    bool seen = false;         // the pilot has been near enough to see it
    bool located = false;      // seen, or its signature locked by the probes
    dvec3 atKm() const { return spot.dir * spot.groundKm; }
};

// What to point at on the HUD: one node, or, from afar, all those of a cluster.
struct GroundMarker {
    ResourceKind kind = ResourceKind::Core;
    dvec3 atKm;                // from the planet's centre, in its own turning frame
    int count = 1;
    double distanceM = 0;      // from the pilot
};

// What gathering asks of the game, and what it tells it.
class GatherHost {
public:
    // The ledger: what is taken there, and the taking.
    virtual bool taken(const PlanetKey& planet, uint32_t id, uint64_t now) const = 0;
    virtual void take(const PlanetKey& planet, uint32_t id) = 0;
    virtual bool probed(const PlanetKey& planet, bool cores) const = 0;   // locked at 100 %
    // Where a node of the current system stands: on the ground, clear of what is solid.
    virtual GroundSpot stand(const ResourceNode& node, double radiusM) const = 0;
    virtual Hold& hold() = 0;
    virtual void holdChanged() = 0;
    virtual std::string keyName(Action action) const = 0;
    virtual void notify(const std::string& text) = 0;
    virtual void sound(Sound sound) = 0;

protected:
    ~GatherHost() = default;
};

// The radius of a node on the ground, in metres.
double nodeSizeM(const ResourceNode& node);

class Gathering {
public:
    explicit Gathering(GatherHost& host) : host_(host) {}

    // Each frame: the nodes of the system the ship is in, what is gone, seen and in reach, and the
    // mining while the key is held.
    void update(double dt, const GatherSituation& at);
    // The Interact key goes down. True when it was for a node, whether or not it could be taken.
    bool interact(const GatherSituation& at);
    // What the key would do here, as a line of hints; empty when nothing is in reach.
    std::string prompt(const GatherSituation& at) const;

    const std::vector<GroundNode>& nodes() const { return nodes_; }
    bool mining() const { return mining_; }
    // What is left on each world that holds something, for the scanner.
    const std::vector<WorldResources>& left() const { return left_; }
    // The located nodes of the world the pilot is near: each when he is near them, a cluster as one
    // from further; those the planet hides are left out.
    std::vector<GroundMarker> markers(const GatherSituation& at) const;

private:
    void follow(const GatherSituation& at);
    void look(const GatherSituation& at);
    void mine(double dt, const GatherSituation& at);
    int usable(const GatherSituation& at) const;       // the node Interact would use: its index, or -1
    PlanetKey worldOf(const GroundNode& n) const { return {galaxy_, system_, n.node.planet}; }

    // What is remembered of a node for the session, whatever system the ship goes to.
    struct Memory {
        bool seen = false;
        double left = -1;      // negative: untouched
    };

    GatherHost& host_;
    bool following_ = false;
    uint64_t seed_ = 0;
    GalaxyCell galaxy_;
    StarId system_;
    PlanetKey hub_;
    std::vector<GroundNode> nodes_;
    std::vector<WorldResources> left_;
    std::unordered_map<PlanetKey, std::unordered_map<uint32_t, Memory>, PlanetKeyHash> memory_;
    bool mining_ = false;      // the key went down on a deposit and is still held
    double mined_ = 0;         // units since the last sound of the pick
};

}  // namespace wx
