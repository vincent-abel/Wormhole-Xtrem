// The plants of a planet: which species grow where, and the colours a world gives them. Every living
// world has its own shade of green (or of something else), and some worlds grow species of their own,
// strange in shape and colour, a few of which glow at night. The choice of a species at a place is a
// pure function of the climate there, so that it can be tested, and of the planet's seed.
#pragma once
#include <cstdint>

#include "galaxy/system.h"

namespace wx {

enum class Species : uint8_t {
    Stone,       // a rock (not a plant at all)
    // Read from files (assets/props), when they are there.
    Broadleaf,   // the trees of the plains and the lowland woods
    AridTree,    // a tree of dry ground, its trunk swollen with water
    Shrub,
    AridShrub,
    // Built from code.
    Conifer,     // on the heights and towards the poles
    Palm,        // on warm coasts and by the water in deserts
    Cactus,      // a column with arms, in the deserts
    Succulent,   // a rosette of thick pointed leaves, on dry ground
    Grass,       // a clump of blades, over the meadows
    DryGrass,    // a pale tuft, on dry ground
    Flowers,     // in patches over the meadows
    Reeds,       // along the banks of lakes and rivers, their feet in the water
    Fern,        // under the trees
    // The species of strange worlds.
    Lantern,     // a slender stem whose drooping stalks end in bulbs
    Spire,       // a cluster of crystalline blades
    Parasol,     // a thick trunk that forks into flat discs of foliage
    Tendril,     // tubes that curl up out of the ground, swollen at their tips
    Glowcap,     // a cluster of small caps
    AlienGrass,  // blades of the world's own colour
    Count
};
constexpr int kSpeciesCount = int(Species::Count);
const char* speciesName(Species s);
// Drawn from the models read from files (else built from code).
inline bool speciesFromFiles(Species s) { return s <= Species::AridShrub; }
// One of those that only grow on strange worlds.
inline bool speciesAlien(Species s) { return s >= Species::Lantern && s < Species::Count; }

// The look of a world's plants.
struct FloraLook {
    float leaf[3] = {0.20f, 0.36f, 0.10f};      // the foliage, multiplied into its own colours
    float needle[3] = {0.10f, 0.22f, 0.12f};    // the needles of the conifers, evergreen
    float dryLeaf[3] = {0.42f, 0.40f, 0.20f};   // that of dry ground
    float grass[3] = {0.22f, 0.36f, 0.10f};     // the tips of the grass
    float bloom[3][3] = {};                     // the colours of its flowers
    float bark[3] = {0.20f, 0.15f, 0.11f};
    float alienBody[3] = {0.4f, 0.2f, 0.5f};    // the strange species: their main colour,
    float alienTip[3] = {0.9f, 0.6f, 0.3f};     // that of their tips,
    float glow[3] = {0.2f, 0.9f, 0.8f};         // and the light they give at night
    double alien = 0;          // share of the places where a strange species grows instead of the usual one
    bool glows = false;        // its strange species shine at night
    Species alienTree[2] = {Species::Lantern, Species::Parasol};   // the tall strange species it grows
    Species alienSmall = Species::Tendril;                         // and the small one
};
// The same for everyone: from the planet's seed and kind alone.
FloraLook floraLook(uint64_t planetSeed, PlanetType type);

// The climate of a place, as the wild cover works it out.
struct FloraPlace {
    PlanetType type = PlanetType::Terran;
    double heightKm = 0;       // above the sea level (the radius)
    double aboveWaterM = 1e9;  // above the level of the nearest water (lake, river or sea)
    bool fresh = false;        // that water is a lake or a river, not the sea
    double latitude = 0;       // sine of the latitude, 0 at the equator .. 1 at a pole
    double forest = 0, dry = 0, bare = 0;   // Terrain::Cover
    double patch = 0.5;        // a smooth noise of the place, 0..1: flowers and ferns grow in its patches
};

enum class FloraSize : uint8_t { Tree, Small, Cover };
// The species that grows at a place, for a plant of that size; `roll` (0..1) chooses among those that may.
Species pickSpecies(const FloraLook& look, FloraSize size, const FloraPlace& place, double roll);
// How warm the place is, 0 (polar or alpine) .. 1 (tropical lowland).
double floraWarmth(const FloraPlace& place);

}  // namespace wx
