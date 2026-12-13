// The buildings of the peoples other than humans (peoples.h), made of the same architectural
// primitives as those of the eras (city_parts.h) and drawn by the same renderers, in materials of their
// own. Each stays inside the lot of its building and under its height, so the collisions, which know a
// building of another people as one block, hold whatever a walker could bump into.
#pragma once
#include <vector>

#include "planet/city_parts.h"

namespace wx {

// The style of the landmark of a settlement of another people: the great hive of the Oomri, the needle
// of the Vessik, the stepped tower of the Taluun with its platforms moored above it.
constexpr uint8_t kAlienLandmark = 7;

// Gives the buildings of a site of another people their measure (the Oomri build low, the Vessik high),
// and makes the one nearest its middle its landmark, taller than the others.
void shapeAlienSite(Site& site);

// Adds the parts of one building of a site of another people, as if the building were not turned
// (cityParts turns them with it). `index`: the building's, for ArchPart::building.
void alienBuildingParts(std::vector<ArchPart>& out, const Site& site, const Building& b, int index, bool ruins);

}  // namespace wx
