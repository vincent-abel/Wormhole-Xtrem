// Real Milky Way stars: the Solar System, nearby neighbours/exoplanets, and the Yale BSC5 bright star catalog.
// Pure C++20 (lives in wx_core) and active only when GalaxyParams::isMilkyWay is true.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "world/types.h"

namespace wx {

inline const dvec3 kSolGalacticPos{26000.0, 20.0, 0.0};
inline constexpr CellKey kSolCell{1, 406, 0, 0};
inline constexpr StarId kSolStarId{kSolCell, 0};
inline constexpr PlanetKey kEarthPlanetKey{{0, 0, 0}, kSolStarId, 2};
// The Sun's own planets, whose names are not for pilots to give.
inline bool isSolPlanet(const PlanetKey& world) { return world.galaxy == GalaxyCell{0, 0, 0} && world.star == kSolStarId; }

// Converts IAU galactic (l deg, b deg, distLy) relative to Sol into Galaxy coordinates.
dvec3 galacticFromSol(double lDeg, double bDeg, double distLy);

// Real stars belonging to `cell` in the Milky Way (Sol is always index 0 of kSolCell).
std::vector<Star> realStarsInCell(const CellKey& cell);

// Galactic position of a named star of the curated list (Sol, the neighbours, the famous giants).
std::optional<dvec3> realStarPosition(const std::string& name);

// Lookups for real stars in the Milky Way (return false if `id` is procedural).
bool realStarName(const StarId& id, std::string& outName);
bool describeRealStar(const StarId& id, StarInfo& outInfo);
bool buildRealSystem(const Galaxy& galaxy, const StarId& id, const Star& star, StarSystem& outSys);

}  // namespace wx
