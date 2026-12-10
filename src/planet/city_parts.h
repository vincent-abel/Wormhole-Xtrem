// What the buildings of a city and the furniture of its plaza are made of: instances of the
// architectural primitives, era by era. The renderer draws them; the tests check that whatever a
// walker could bump into stands inside what the collisions know of.
#pragma once
#include <cstdint>
#include <vector>

#include "planet/site.h"
#include "world/arch_mesh.h"
#include "world/arch_shape.h"

namespace wx::model {
struct SiteDressing;
}

namespace wx {

// What a part is made of, as the shader of the buildings paints it.
enum class PartKind : uint8_t {
    Facade = 0,   // walls with the era's windows
    Stone = 1,    // plinths, cornices, piers, kerbs, standing stones
    Metal = 2,    // frames, fins, masts, ironwork
    Beacon = 3,   // fires, warning lights, furnace stacks
    Roof = 4,     // tiles, slates, thatch, roof panels
    Glass = 5,    // domes, crowns, skybridge glazing, balustrades
    Foliage = 6,  // trees, shrubs, hedges
    Water = 7,    // the water of channels and basins
    Lamp = 8,     // the glowing head of a lamp post
};

// One instance of a primitive: the shape scaled to (halfW, top - bottom, halfD), turned by `yaw` (its
// own x axis along (cos yaw, sin yaw) in the site's (x, z)) and set at (x, z), in metres.
struct ArchPart {
    ArchShape shape = ArchShape::BevelBox;
    PartKind kind = PartKind::Facade;
    float x = 0, z = 0, halfW = 1, halfD = 1, bottom = 0, top = 1, yaw = 0;
    float style = 0;      // pattern of the facade, per era
    float seed = 0;       // 0..1, varies the materials
    bool roof = false;    // its flat top is a roof that may carry a landing pad
    bool round = false;   // its walls wrap round: windows follow the circumference
    float r = 1, g = 1, b = 1;
    int building = -1;    // the building it belongs to, or -1 (plaza, skybridges)
    bool shades = false;  // goes into the map of roof heights that the shadows read
    // A sculpted part with a mesh of its own; `shape` then only names the box it fits in (BevelBox).
    LoftSpec loft;
};

// Every part of a site's buildings, its skybridges and its plaza furniture. The buildings a dressing
// draws from models are left out, and so are the skybridges that would reach them; a null or empty
// dressing gives every building.
std::vector<ArchPart> cityParts(const Site& site, const model::SiteDressing* dressing = nullptr);

}  // namespace wx
