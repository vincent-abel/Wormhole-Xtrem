#include "planet/flora.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "core/math.h"

namespace wx {

namespace {

// A colour from its hue (0..1 round the wheel), saturation and value.
void hsv(double h, double s, double v, float out[3]) {
    h = (h - std::floor(h)) * 6.0;
    const int i = int(h) % 6;
    const double f = h - std::floor(h), p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    double r = v, g = t, b = p;
    switch (i) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        default: r = v; g = p; b = q; break;
    }
    out[0] = float(r);
    out[1] = float(g);
    out[2] = float(b);
}

}  // namespace

const char* speciesName(Species s) {
    static const char* const names[kSpeciesCount] = {"stone",  "broadleaf", "arid tree", "shrub",   "arid shrub", "conifer", "palm",
                                                     "cactus", "succulent", "grass",     "dry grass", "flowers",  "reeds",   "fern",
                                                     "lantern", "spire",    "parasol",   "tendril", "glowcap",    "alien grass"};
    return names[std::clamp(int(s), 0, kSpeciesCount - 1)];
}

FloraLook floraLook(uint64_t planetSeed, PlanetType type) {
    FloraLook f;
    Rng rng(hashCombine(planetSeed, 0x464C4F52ull));
    // The greens of the worlds where things grow are not all the same: bluer, yellower, darker, or
    // turning to the colours of autumn on some.
    const double hue = 0.27 + rng.range(-0.07, 0.10), sat = rng.range(0.55, 0.78), val = rng.range(0.30, 0.42);
    hsv(hue, sat, val, f.leaf);
    hsv(hue + 0.06, sat * 0.75, val * 0.62, f.needle);
    hsv(hue - 0.06 - rng.range(0.0, 0.05), sat * 0.6, val * 1.15, f.dryLeaf);
    hsv(hue - 0.015 + rng.range(-0.02, 0.02), sat * 0.92, val * 1.05, f.grass);
    if (rng.uniform() < 0.15) {
        // An autumn of its own: the leaves of its woods are reds and golds.
        hsv(rng.range(0.03, 0.11), 0.75, 0.42, f.leaf);
    }
    for (int i = 0; i < 3; ++i) {
        // Its flowers: a main colour, and two others near it on the wheel or opposite.
        static const double kFlowerHues[] = {0.0, 0.08, 0.14, 0.62, 0.75, 0.83, 0.92};
        const double h = i == 0 ? kFlowerHues[rng.rangeInt(0, 6)] : rng.range(0.0, 1.0);
        hsv(h, i == 2 ? 0.08 : rng.range(0.6, 0.9), rng.range(0.75, 0.95), f.bloom[i]);
    }
    hsv(rng.range(0.05, 0.10), rng.range(0.30, 0.50), rng.range(0.16, 0.24), f.bark);

    // Some worlds grow species of their own: most on living worlds, a few on deserts and on ice.
    double chance = 0;
    switch (type) {
        case PlanetType::Terran: case PlanetType::Ocean: chance = 0.4; break;
        case PlanetType::Desert: chance = 0.45; break;
        case PlanetType::Ice: chance = 0.35; break;
        case PlanetType::Lava: chance = 0.2; break;
        default: break;
    }
    if (rng.uniform() < chance) {
        f.alien = rng.range(0.55, 0.95);
        // Their colours, far from green: violets, reds, teals, oranges, blues.
        static const double kAlienHues[] = {0.78, 0.86, 0.96, 0.02, 0.08, 0.50, 0.55, 0.62, 0.70};
        const double h = kAlienHues[rng.rangeInt(0, 8)] + rng.range(-0.02, 0.02);
        hsv(h, rng.range(0.5, 0.75), rng.range(0.30, 0.45), f.alienBody);
        hsv(h + rng.range(0.25, 0.5) * (rng.uniform() < 0.5 ? 1 : -1), rng.range(0.6, 0.9), rng.range(0.75, 0.95), f.alienTip);
        f.glows = rng.uniform() < 0.65;
        hsv(rng.range(0.0, 1.0), rng.range(0.55, 0.85), 1.0, f.glow);
        // Their grass and the leaves of their usual trees take the same strange colour.
        hsv(h + rng.range(-0.04, 0.04), 0.55, 0.40, f.grass);
        hsv(h + rng.range(-0.06, 0.06), 0.65, 0.34, f.leaf);
        static const Species kTall[] = {Species::Lantern, Species::Spire, Species::Parasol};
        const int a = rng.rangeInt(0, 2), b = (a + 1 + rng.rangeInt(0, 1)) % 3;
        f.alienTree[0] = kTall[a];
        f.alienTree[1] = kTall[b];
        f.alienSmall = rng.uniform() < 0.5 ? Species::Tendril : Species::Glowcap;
        // On ice and lava only the hardy crystals and caps.
        if (type == PlanetType::Ice || type == PlanetType::Lava) {
            f.alienTree[0] = f.alienTree[1] = Species::Spire;
            f.alienSmall = Species::Glowcap;
            f.glows = true;
        }
    }
    return f;
}

double floraWarmth(const FloraPlace& place) {
    const double lat = std::fabs(place.latitude);
    return saturate(1.0 - 1.25 * lat * lat - 0.35 * std::max(place.heightKm, 0.0) + (place.type == PlanetType::Desert ? 0.25 : 0.0));
}

Species pickSpecies(const FloraLook& look, FloraSize size, const FloraPlace& place, double roll) {
    const double warm = floraWarmth(place);
    const bool arid = place.dry > 0.5 || place.type == PlanetType::Desert;
    const bool cold = place.type == PlanetType::Ice || place.type == PlanetType::Lava;
    // The strange species take a share of the places, the largest where nothing else would grow. The
    // first part of the roll chooses them, the rest is spread over the usual ones.
    double alien = look.alien;
    if (cold) alien = look.alien > 0 ? 1.0 : 0.0;
    if (roll < alien) {
        const double r = roll / std::max(alien, 1e-9);
        switch (size) {
            case FloraSize::Tree: return look.alienTree[r < 0.55 ? 0 : 1];
            case FloraSize::Small: return r < 0.7 ? look.alienSmall : (look.alienSmall == Species::Tendril ? Species::Glowcap : Species::Tendril);
            case FloraSize::Cover:
                if (cold) return Species::Glowcap;
                return r < 0.82 ? Species::AlienGrass : look.alienSmall;
        }
    }
    const double r = alien < 1.0 ? (roll - alien) / (1.0 - alien) : roll;
    const bool shore = place.aboveWaterM < 6.0;
    switch (size) {
        case FloraSize::Tree: {
            if (place.type == PlanetType::Desert) {
                // By the water of an oasis, palms; elsewhere the cacti and the trees of dry ground.
                if (place.fresh && place.aboveWaterM < 12.0) return Species::Palm;
                return r < 0.6 ? Species::Cactus : Species::AridTree;
            }
            // Palms along warm shores, a coconut grove on the coast of a tropical sea.
            if (warm > 0.72 && place.aboveWaterM < (place.fresh ? 5.0 : 25.0) && place.heightKm < 0.12) return r < 0.85 ? Species::Palm : Species::Broadleaf;
            // Conifers up the mountains and towards the poles, more and more until they are all there is.
            const double conifer = smoothstep(0.65, 0.25, warm) * 0.95 + 0.05;
            if (r < conifer) return Species::Conifer;
            if (arid) return warm > 0.55 && r > 0.75 ? Species::Cactus : Species::AridTree;
            return Species::Broadleaf;
        }
        case FloraSize::Small: {
            if (arid) return r < 0.45 ? Species::Succulent : (warm > 0.6 && r < 0.6 ? Species::Cactus : Species::AridShrub);
            if (place.forest > 0.4 && place.patch > 0.45 && r < 0.6) return Species::Fern;
            if (warm < 0.3 && r < 0.5) return Species::Conifer;   // young ones, small
            return Species::Shrub;
        }
        case FloraSize::Cover: {
            // Reeds along the fresh water, their feet in it.
            if (place.fresh && place.aboveWaterM < 1.6 && !(place.type == PlanetType::Desert && r > 0.6)) return Species::Reeds;
            if (arid) return r < 0.2 && warm > 0.5 ? Species::Succulent : Species::DryGrass;
            if (shore && !place.fresh && warm > 0.5) return Species::DryGrass;   // the dune grass of a beach
            // Flowers in patches over the meadows, ferns in the woods, grass everywhere else.
            if (place.forest > 0.5 && place.patch > 0.5 && r < 0.5) return Species::Fern;
            if (place.forest < 0.5 && place.patch > 0.62 && r < 0.75 && warm > 0.25) return Species::Flowers;
            return Species::Grass;
        }
    }
    return Species::Grass;
}

}  // namespace wx
