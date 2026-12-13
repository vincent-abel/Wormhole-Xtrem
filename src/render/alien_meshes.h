// The bodies and the ships of the peoples other than humans (planet/peoples.h), built from code as
// triangles on the CPU. A body is cut into parts that its renderer moves (legs, neck, tendrils), each
// about a pivot; a ship's ring may turn about its own axis.
//
// - Oomri: a long body carried level on six jointed legs, a neck raised in front under a broad flat
//   head with two glowing eyes and a crest, a short tail.
// - Vessik: a faceted body high on three stilt legs set round it, a thin stalk carrying a crystal lens.
// - Taluun: a bell that floats, its rim scalloped, a glowing core under it, eight tendrils and two
//   arms hanging from it.
#pragma once
#include <array>
#include <vector>

#include "planet/peoples.h"
#include "planet/site.h"

namespace wx {

// What a vertex is made of, as the renderers paint it.
enum class AlienMat : uint8_t {
    Skin = 0,     // the body, the hull
    Second = 1,   // belly, crest, inner bell; fins, sails
    Glow = 2,     // eyes, cores, lifters
    Dark = 3,     // feet, joints, trim
    Crystal = 4,  // lenses, canopies, crystal hulls
};

struct AlienVertex {
    float px = 0, py = 0, pz = 0;
    float nx = 0, ny = 1, nz = 0;
    float part = 0;     // which part moves it (see the parts of each people below)
    float weight = 0;   // 0 at the root of a limb .. 1 at its tip
    float mat = 0;      // AlienMat
};

// Parts of a body. Oomri: 1..6 the legs (left, right; front to back), 7 neck and head, 8 tail.
// Vessik: 1..3 the legs, 7 stalk and lens. Taluun: 1..8 the tendrils, 9 and 10 the arms. 0: the body.
constexpr int kAlienParts = 12;
constexpr int kAlienLods = 2;

struct AlienBody {
    std::vector<AlienVertex> vertices;          // unindexed triangles, counter-clockwise from outside
    std::array<float, kAlienParts * 3> pivots{};   // of each part, metres
    float height = 2;                           // the top of the head
    float hover = 0;                            // the lowest point above the ground (the Taluun float)
};
// Standing at the origin, facing +z, feet on y = 0. `lod` 0 is the full mesh, 1 a coarse one.
AlienBody buildAlienBody(People people, int lod);

constexpr int kAlienShipDesigns = 2;
struct AlienShip {
    std::vector<AlienVertex> vertices;   // part 1: the ring that turns about the z axis through the hull's centre
    float length = 20, halfWidth = 4, height = 6;
    float centreY = 4;                   // of the hull, above the ground it is parked on
};
// Design 0: the large ship of that people (20 to 30 m), 1: a small one (10 to 16 m). Nose towards +z.
AlienShip buildAlienShip(People people, int design, int lod);

// A ship of a settlement of another people: parked on open ground between its buildings, or flying
// round a circle over it.
struct AlienShipPlan {
    int design = 0;
    bool parked = true;
    float x = 0, z = 0, heading = 0;      // parked: where (metres of the site); flying: the centre of its circle
    float radius = 0, height = 0;         // flying: of its circle, and how high over the ground
    float speed = 0;                      // flying: metres per second, negative clockwise seen from above
    float phase = 0, seed = 0;
};
// The ships of a site: none for humans or in ruins, more for a larger place. Each parked one is clear,
// over the whole of its hull and with room to walk round it, of every building, of the gate, of the
// things of a plaza and its avenue, of the lanes and of the others.
std::vector<AlienShipPlan> planAlienShips(const Site& site);
// Where a ship is at a time: x, y (over the levelled ground), z, heading (radians from north towards
// east) and bank (radians, leaning to the right).
void alienShipAt(const AlienShipPlan& plan, People people, double time, float out[5]);
// The length of a ship of that design, without building its mesh, and its half width (from its coarse mesh).
float alienShipLength(People people, int design);
float alienShipHalfWidth(People people, int design);

}  // namespace wx
