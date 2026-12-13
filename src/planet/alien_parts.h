// The buildings of the peoples other than humans (peoples.h), made of the same architectural
// primitives as those of the eras (city_parts.h) and drawn by the same renderers, in materials of their
// own. Each stays inside the lot of its building and under its height, so the collisions, which know a
// building of another people as one block, hold whatever a walker could bump into.
#pragma once
#include <cstdint>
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
// The pool of light one throws on the ground, as the site's ground shader draws it (site_renderer.cpp):
// exp(-r^2 / spread2) times peak, in its own colour. The two are kept in step with that shader.
struct AlienPool {
    float spread2, peak;
};
AlienPool alienPool(People people, const AlienLight& light);
// The same pools added up over a square of 2 halfM metres a side round the site's centre, size by size
// texels of rgb (row by row, from the south-west): what the ground and the air read from afar, where
// the pools are no longer drawn one by one, so that the far glow of a town lies where its lights are.
// Each texel holds the mean over its area. Empty when there are no lights.
struct AlienLightMap {
    int size = 0;
    float halfM = 0;
    std::vector<float> rgb;
    // The mean light round a point, as the GPU's bilinear filter reads it (for tests).
    void at(double x, double z, float out[3]) const;
};
AlienLightMap alienLightMap(People people, const std::vector<AlienLight>& lights);
// The coarse likeness of a pool's pattern (the Oomri's mottling, the Vessik's rays, the slats of the
// Taluun's lanterns) that the map keeps, as a factor of the plain pool at dx, dz metres from the
// light, where a texel spans `texel` metres: about 1 on average, 1 within a texel or two of the light.
float alienPoolPattern(People people, const AlienLight& light, float dx, float dz, float texel);
// How far from a light its pool is drawn at all (metres), in every people's shape of it.
float alienPoolReach(People people, const AlienLight& light);
// Which lights light each cell of a square grid round the site's centre, for the ground near the
// camera, which draws each pool in its own shape and needs to find the few that reach a point: for
// each of cells by cells cells of cellM metres (row by row, from the south-west), up to kPerCell
// indices into the lights, the strongest there first, kNone after the last. Empty without lights.
struct AlienLightGrid {
    static constexpr int kPerCell = 8;
    static constexpr uint16_t kNone = 0xFFFF;
    int cells = 0;
    float halfM = 0, cellM = 8;
    std::vector<uint16_t> index;
    // The lights listed for the cell of a point (none outside the grid).
    const uint16_t* at(double x, double z) const;
};
AlienLightGrid alienLightGrid(People people, const std::vector<AlienLight>& lights, float cellM = 8.0f);
// The lights of a site gathered into at most `most` points, for a settlement seen from afar: each where
// the lights it stands for are (their mean place), in their mean colour, with their share of all of
// them, so that the points give out the light of the whole where it is.
struct AlienGlow {
    float x, z;
    float rgb[3];
    float share;
};
std::vector<AlienGlow> alienGlows(const std::vector<AlienLight>& lights, size_t most);
// Their parts, as street furniture (ArchPart::building -1).
void alienLightParts(std::vector<ArchPart>& out, const Site& site, const std::vector<AlienLight>& lights);

// Adds the parts of one building of a site of another people, as if the building were not turned
// (cityParts turns them with it). `index`: the building's, for ArchPart::building.
void alienBuildingParts(std::vector<ArchPart>& out, const Site& site, const Building& b, int index, bool ruins);

}  // namespace wx
