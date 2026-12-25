// Deterministic rare stable orbital wormholes: bijectively paired between star systems
// across the galaxy. Pure functions of the galaxy seed and star IDs.
#pragma once
#include <optional>
#include <string>

#include "core/math.h"
#include "galaxy/galaxy.h"

namespace wx {

struct OrbitalWormhole {
    dvec3 posKm;                 // position relative to the local star, km
    double radiusKm = 2500.0;    // traversal capture radius, km
    double orbitAu = 0.0;        // orbital distance from the local star, AU
    StarId destStar;             // paired destination star
    dvec3 destStarPos;           // destination star galactic position, ly
    dvec3 destPosKm;             // paired wormhole position relative to destStar, km
    std::string destName;        // destination star name
};

// Returns the stable orbital wormhole in `id`'s system if one exists, or std::nullopt.
// Pairing is guaranteed bijective: if A pairs with B, then B pairs with A (and A != B).
std::optional<OrbitalWormhole> orbitalWormholeOf(const Galaxy& galaxy, const StarId& id, const Star& star);

}  // namespace wx
