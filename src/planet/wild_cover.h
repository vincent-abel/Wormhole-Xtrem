// What stands on the open ground of a planet, away from its gate: rocks, shrubs, trees and the grass,
// flowers and reeds of the ground cover, their species chosen by the kind of world and the climate of
// the place (flora.h), scattered over a grid laid on the faces of the cube-sphere. Every place is drawn
// from the planet's seed alone, so that all players see the same ones. The places round a point are
// worked out a few at a time and kept, for they cost a height of the ground each.
#pragma once
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "planet/flora.h"

namespace wx {

class Terrain;

constexpr int kWildDrawnLevels = 8;   // kDrawnLevels (drawn_ground.h)

// Cover: a clump of the ground cover (grass, flowers, reeds...), small and close by.
enum class WildKind : uint8_t { Rock, Shrub, Tree, Cover };

struct WildThing {
    WildKind kind = WildKind::Rock;
    bool arid = false;        // a plant of dry ground (else of a green one)
    Species species = Species::Stone;
    dvec3 posKm;              // its foot, in the planet's own frame
    dvec3 up;                 // unit, from the planet's centre
    float sizeM = 1;          // height of a plant, size of a rock
    float heading = 0, seed = 0;
    uint8_t tier = 0;         // of the grid it stands on (wildTier)
    float groveShare = 0;     // a tree of the far forest: the share of the trees it stands for that grow in groves
    // A tree of the far forest: how much higher than its foot the ground is drawn there at each level of
    // detail of the terrain's mesh (DrawnGround), metres, for the levels it is drawn at from its reach.
    float drawnM[kWildDrawnLevels] = {};
    // Round what one cannot walk through, in metres: a rock's bulk, a tree's trunk; 0 for a shrub.
    double solidRadiusM() const;
};

// The sizes of things: the large ones far, on a coarse grid; the small ones nearer, on a finer one; the
// ground cover nearest, on the finest; and the trees of the groves (the stands of conifers below the
// tree line, the clumps of the woods, the stands of cacti) on a grid of their own, fine enough for the
// trees of a grove to stand close together, only where the noise of the groves says one grows.
constexpr int kWildTiers = 4;
// Beyond them, the far forest: trees alone, on a coarser grid of its own out to some kilometres, fewer
// than the large things and the groves hold near by but standing for them, so that wooded hills stay
// wooded to the horizon. It is kept apart (a WildCover of the far reach), for it is only seen.
constexpr int kFarTreeTier = kWildTiers;
struct WildTier {
    double cellM, rangeM;
};
const WildTier& wildTier(int tier);   // 0 .. kFarTreeTier
// Which face of the cube a direction falls on, and its angles there (each from -pi/4 to pi/4): the grids
// of the wild cover and of the sward are even in these angles.
void wildFaceAngles(const dvec3& d, int& face, double& a, double& b);

// What one place of the grid holds, if anything. Pure: the same for the same arguments.
bool wildThingAt(const Terrain& terrain, uint64_t planetSeed, int tier, int face, int64_t i, int64_t j, WildThing& out);

class WildCover {
public:
    enum class Reach { Near, Far };   // the tiers of the wild cover proper, or the far forest alone
    WildCover(const Terrain& terrain, uint64_t planetSeed, Reach reach = Reach::Near) : terrain_(terrain), seed_(planetSeed), far_(reach == Reach::Far) {}
    WildCover(const WildCover&) = delete;   // full_ points into its own places
    WildCover& operator=(const WildCover&) = delete;
    // Fills in the places within reach of `dir` (unit, planet frame), at most `budget` new ones, and
    // forgets those far behind. False while some within reach are still to be worked out.
    bool update(const dvec3& dir, int budget);
    // Changes each time places are added or forgotten.
    uint64_t revision() const { return revision_; }
    // Those within `rangeM` of `posKm` (planet frame).
    void near(const dvec3& posKm, double rangeM, std::vector<const WildThing*>& out) const;
    void visit(const std::function<void(const WildThing&)>& each) const;
    size_t places() const;
    // Feet (planet frame) moved out of the rocks and trunks they would stand in, for a walker of `radiusM`.
    dvec3 pushWalkerOut(const dvec3& feetKm, double radiusM) const;

private:
    struct Place {
        bool full = false;
        WildThing thing;
        std::vector<WildThing> cluster;   // undergrowth clustered around a tree's base
    };
    const Terrain& terrain_;
    uint64_t seed_;
    bool far_ = false;
    std::unordered_map<uint64_t, Place> places_[kWildTiers + 1];
    // The cell of each tier the places are worked out round, and the first ring round it not yet
    // worked out: once all within reach of it are, while the walker stays in it there is nothing to do.
    struct Settled {
        bool done = false;
        int face = -1;
        int64_t i = 0, j = 0;
        int64_t ring = 0;
    };
    Settled settled_[kWildTiers + 1];
    std::vector<const WildThing*> full_;   // the places that hold something, in all the tiers
    uint64_t revision_ = 0;
};

}  // namespace wx
