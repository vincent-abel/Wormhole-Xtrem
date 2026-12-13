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

// A light of another people's streets and plaza in place of human lamp posts: the Oomri's glowing pods
// on stalks and their clusters of glowcaps, the Vessik's lit crystal shards, the Taluun's lanterns
// hung from crooks. The site's renderer lights the ground round the nearest of them.
struct AlienLight {
    float x, z;
    float height;    // of its glowing part, metres
    float rgb[3];    // its light
    float seed;      // 0..1
    uint8_t form;    // which of the people's two forms
};
// The lights of a living site of another people (none for humans, in ruins or for a site without a
// city): along its streets and lanes, round its plaza, clear of its buildings and plaza things.
std::vector<AlienLight> alienLights(const Site& site);
// Their parts, as street furniture (ArchPart::building -1).
void alienLightParts(std::vector<ArchPart>& out, const Site& site, const std::vector<AlienLight>& lights);

// Adds the parts of one building of a site of another people, as if the building were not turned
// (cityParts turns them with it). `index`: the building's, for ArchPart::building.
void alienBuildingParts(std::vector<ArchPart>& out, const Site& site, const Building& b, int index, bool ruins);

}  // namespace wx
