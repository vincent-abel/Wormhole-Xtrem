// The sward: the dense, low grass that covers the main ground of a living world round the walker, a
// tuft in every cell of a fine grid laid on the faces of the cube-sphere. Each tuft stands on the slope
// of the ground it grows on and takes its colour as it is drawn (an estimate of that colour is kept for
// where its foot is hidden from the eye), and grows only where the ground is
// drawn as grass: not on the rock of steep or bare ground, nor on sand, dirt, snow or the beach, nor in
// the water, nor on the ground of a gate or a settlement. Like the wild cover, every tuft is drawn from the planet's seed
// alone, and the cells are worked out a patch at a time and kept while the walker is near.
#pragma once
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "core/math.h"

namespace wx {

class Terrain;

struct SwardTuft {
    dvec3 posKm;              // its foot, in the planet's own frame
    dvec3 normal;             // of the ground there, unit, planet frame
    float rgb[3] = {0, 0, 0}; // about the colour the ground shader gives the ground there (linear, unlit)
    float heightM = 0.3f;     // how high its blades stand (0 where nothing grows)
    float dry = 0;            // 0 green .. 1 turned to straw (towards dry or sandy ground)
    float heading = 0, seed = 0;
};

class Sward {
public:
    static constexpr double kCellM = 0.8;      // one tuft per cell
    static constexpr int kPatchCells = 8;      // cells along a side of a patch, worked out at once
    static constexpr double kRangeM = 48.0;    // tufts are kept this far round the walker

    Sward(const Terrain& terrain, uint64_t planetSeed);
    // Whether this world grows a sward at all.
    bool grows() const { return grows_; }
    // Works out the patches within reach of `dir` (unit, planet frame), at most `budget` of them, and
    // forgets those far behind. False while some within reach are still to be worked out.
    bool update(const dvec3& dir, int budget);
    void visit(const std::function<void(const SwardTuft&)>& each) const;
    // Each patch kept: its middle (unit, planet frame) and its tufts.
    void visitPatches(const std::function<void(const dvec3& middle, const std::vector<SwardTuft>& tufts)>& each) const;
    size_t tufts() const;
    // Changes whenever a patch is worked out or forgotten.
    uint64_t revision() const { return revision_; }

    // The share of the main ground (the grass of a living world) that the ground shader draws at a
    // place: what is left once the rock, the secondary ground (sand, dirt), the beach and the snow
    // have taken theirs. `slope` 0 flat .. 1 vertical, as Terrain::color takes it. Pure.
    static double mainGround(const Terrain& terrain, uint64_t planetSeed, const dvec3& dir, double rawH, double waterKm, double slope, double dry,
                             double bare);

private:
    void fill(int face, int64_t pi, int64_t pj, std::vector<SwardTuft>& out) const;
    const Terrain& terrain_;
    uint64_t seed_;
    bool grows_ = false;
    uint64_t revision_ = 0;
    struct Patch {
        dvec3 middle;                 // unit, planet frame
        std::vector<SwardTuft> tufts;
    };
    std::unordered_map<uint64_t, Patch> patches_;
};

}  // namespace wx
