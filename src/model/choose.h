// The deterministic choices made for one instance of a prefab: which variant each reference takes,
// which optional references stay, which member of each one-of group, the extra scale, the mirror and
// the tint. Every draw is a hashCombine of the instance's seed with the names involved (never a shared
// random stream), so the same seed gives the same instance on every machine, whatever the order of the
// files, and adding a variant only moves the instances it now wins (rendezvous hashing).
#pragma once
#include <cstdint>
#include <vector>

#include "model/model_catalog.h"

namespace wx::model {

struct Choice {
    uint64_t seed = 0;
    std::vector<int> refModel;       // model index per prefab reference, -1 = left out
    std::vector<uint64_t> refSeeds;  // per reference: what its model's own opt_ and one_ children are drawn from
    bool mirror = false;         // the whole prefab turned over (x -> -x)
    float extraScale = 1;
    uint32_t tint = 0xFFFFFFFFu; // RGBA8, for tint_ materials
};

// A nested prefab is kept or left out as a whole, and what it chooses inside is drawn from a seed of its
// own for each place it stands in.
Choice chooseInstance(const Prefab& p, const ModelCatalog& cat, uint64_t seed);
// Which parts of a model an instance keeps (part indices; every level of detail of a kept part), given
// the reference's own seed (Choice::refSeeds). A part inside one that is left out is left out with it.
std::vector<int> keptParts(const Model& m, uint64_t seed);

}  // namespace wx::model
