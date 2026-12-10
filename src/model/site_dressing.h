// Which buildings of a city are drawn from models instead of the procedural primitives, and how: the
// prefab each takes, its choices, its turn (a quarter turn towards the gate), its scale fitted to the
// lot, and the solid boxes the collisions get in its place. Deterministic: it depends only on the
// site, the building's seed and the catalogue (its fingerprint), and uses only exactly rounded
// arithmetic (+ - * /, min, fabs): no transcendental function, so every machine agrees.
//
// The empty dressing (no catalogue, or nothing eligible) changes nothing anywhere.
#pragma once
#include <cstdint>
#include <vector>

#include "model/compose.h"
#include "planet/site.h"

namespace wx::model {

struct DressedBuilding {
    int building = -1;        // index into Site::buildings; -1 for an instance placed by hand (the preview)
    int prefab = -1;          // index into ModelCatalog::prefabs
    Choice choice;
    Composed composed;        // in prefab space
    uint8_t quarterTurns = 0; // q: yaw q * 90 degrees about +Y (+Z towards +X); q = 0 keeps the front north
    float x = 0, z = 0;       // where the prefab's origin stands, site metres
    float scale = 1;
    float top = 0;            // highest point, metres above the ground
    std::vector<Box> solids;  // site metres
};
struct SiteDressing {
    std::vector<int> byBuilding;   // index into dressed per building, -1 = procedural
    std::vector<DressedBuilding> dressed;
    bool empty() const { return dressed.empty(); }
    // The dressed instance of a building, or nullptr.
    const DressedBuilding* of(size_t building) const {
        return building < byBuilding.size() && byBuilding[building] >= 0 ? &dressed[size_t(byBuilding[building])] : nullptr;
    }
};

SiteDressing dressSite(const Site& site, const ModelCatalog& cat);

// Places an instance at (x, z) turned by q quarter turns and scaled: fills `solids` and `top`.
void placeDressed(DressedBuilding& d);
// A point of prefab space at its place on the site.
void dressedPoint(const DressedBuilding& d, const float p[3], float out[3]);

}  // namespace wx::model
