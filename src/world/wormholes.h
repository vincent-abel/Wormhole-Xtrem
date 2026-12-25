// Deterministic rare stable orbital wormholes: bijectively paired between star systems
// across the galaxy, plus stabilized low-orbit City Wormholes above select advanced
// Sci-Fi metropolises. Pure functions of the galaxy seed and star IDs.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/math.h"
#include "galaxy/galaxy.h"

namespace wx {

struct Planet;

struct OrbitalWormhole {
    dvec3 posKm;                 // position relative to the local star, km (at world clock 0)
    double radiusKm = 2500.0;    // traversal capture radius, km
    double orbitAu = 0.0;        // orbital distance from the local star, AU
    StarId destStar;             // paired destination star
    dvec3 destStarPos;           // destination star galactic position, ly
    dvec3 destPosKm;             // paired wormhole position relative to destStar, km
    std::string destName;        // destination star/world name
    bool cityOrbital = false;    // true when stabilized in low orbit above an advanced Sci-Fi metropolis
    int hostPlanet = -1;         // planet index hosting this city orbital wormhole (-1 for deep-system)
    int destPlanet = -1;         // paired destination planet index (-1 for deep-system)
    dvec3 localOffsetKm;         // geostationary offset from host planet centre in planet's body frame, km
};

// Returns the stable deep-system orbital wormhole in `id`'s system if one exists, or std::nullopt.
// Pairing is guaranteed bijective: if A pairs with B, then B pairs with A (and A != B).
std::optional<OrbitalWormhole> orbitalWormholeOf(const Galaxy& galaxy, const StarId& id, const Star& star);

// Geostationary body-frame offset (from planet centre, km) for a stabilized low-orbit City Wormhole
// visible high in the sky above the city plaza and safely outside the atmosphere.
dvec3 cityWormholeBodyOffsetKm(const Planet& planet);

// Returns a stabilized low-orbit City Wormhole for an eligible advanced Sci-Fi Metropolis in `id`'s
// system (Earth/Sol hub or a deterministic subset of natural Sci-Fi Metropolis gate worlds),
// bijectively paired to another distant advanced Sci-Fi Metropolis.
std::optional<OrbitalWormhole> cityOrbitalWormholeOf(const Galaxy& galaxy, const StarId& id, const std::vector<Planet>& planets);

// Builds a deterministic low-orbit City Wormhole above `planet` paired to a distant advanced
// Sci-Fi Metropolis (used when CLI era/state overrides promote a city to Sci-Fi Metropolis).
std::optional<OrbitalWormhole> cityOrbitalWormholeForPlanet(const Galaxy& galaxy, const StarId& id, const Planet& planet);

}  // namespace wx
