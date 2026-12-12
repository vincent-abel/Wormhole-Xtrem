// Which buildings of a city are drawn from models instead of the procedural primitives, and how: the
// prefab each takes, its choices, its turn (a quarter turn towards the gate), its scale fitted to the
// lot, and the solid boxes the collisions get in its place. Deterministic: it depends only on the
// site, the building's seed and the catalogue (its fingerprint), and uses only exactly rounded
// arithmetic (+ - * /, min, fabs; turns by model/turn.h), so every machine agrees. The one thing left to
// the C library is the turn and the scale of a ref_ empty, worked out once (atan2, cbrt) when a Blender
// file is read and rounded to a float.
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
    float yaw = 0;            // then turned with its building (Building::yaw), about (x, z)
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

// Whether a city prefab may stand on a building's lot, and what is in the way otherwise.
enum class LotFit : uint8_t { Fits, Nothing /* shows nothing there */, Scale, Height, Outside /* reaches beyond the lot */ };
// Makes the prefab's choices for that lot, turns and scales it: `out` holds them, also when it does not fit.
LotFit fitOnLot(const Site& site, size_t building, const ModelCatalog& cat, int prefab, DressedBuilding& out);

SiteDressing dressSite(const Site& site, const ModelCatalog& cat);

// Places an instance at (x, z) turned by q quarter turns and scaled: fills `solids` and `top`.
void placeDressed(DressedBuilding& d);
// A point of prefab space at its place on the site.
void dressedPoint(const DressedBuilding& d, const float p[3], float out[3]);

}  // namespace wx::model
