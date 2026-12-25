// What lies on the worlds for a pilot to take: energy cores in the systems whose gate began dormant,
// and deposits of materials on dry rocky worlds and in dead cities. All of it follows from the seeds,
// so every machine finds the same things at the same places; what was taken is kept apart, in a
// WorldLedger. Also what jumps cost in fuel, and the modules in materials.
#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "galaxy/system.h"
#include "world/gameplay.h"
#include "world/types.h"

namespace wx {

enum class ResourceKind : uint8_t { Core, Deposit, Debris };   // debris: a deposit in a dead city

struct ResourceNode {
    uint32_t id = 0;           // which one of its world: stable, and what a WorldLedger calls it
    ResourceKind kind = ResourceKind::Core;
    int planet = 0;            // of the system
    dvec3 dir;                 // where on the ground: unit vector from the centre, in the planet's own turning frame
    uint32_t look = 0;         // its turn and shape
    bool core() const { return kind == ResourceKind::Core; }
};

// The ids below this one are those of the cores.
inline constexpr uint32_t kFirstDepositId = 100;

// Everything that lies in a system. `lit`: its gate was lit from the start, and it holds no cores.
std::vector<ResourceNode> systemResources(const StarSystem& system, const GalaxyCell& galaxy, const PlanetKey& hub, bool lit);

// What a pilot remembers of a node: that he has been near enough to see it, and what he left of a
// deposit he began to mine.
struct NodeNote {
    bool seen = false;
    double left = -1;          // units; negative: untouched
    bool blank() const { return !seen && left < 0; }
};
using NodeNotes = std::unordered_map<PlanetKey, std::unordered_map<uint32_t, NodeNote>, PlanetKeyHash>;

// Fuel for a jump of that length; inside a system the length does not count.
double jumpFuel(double distanceLy, bool insideSystem);
// Materials for a module (build/prefabs.h), and what removing it gives back.
double moduleCost(uint16_t prefab);
double moduleRefund(uint16_t prefab);

// What the ship carries.
struct Hold {
    double fuel = 0;
    int cores = 0;
    double materials = 0;
};
Hold newHold();                 // of a pilot who starts: the tank full, nothing else
Hold sane(Hold hold, double maxMaterials = play::kMaterialsHeld);   // within what it takes

}  // namespace wx
