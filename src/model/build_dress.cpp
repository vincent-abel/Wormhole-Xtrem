#include "model/build_dress.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "core/hash.h"

namespace wx::model {

uint64_t structureSeed(const StructureRecord& s) {
    const long long turn = ((std::llround(double(s.yaw) / (std::numbers::pi / 12.0)) % 24) + 24) % 24;
    return hashCombine(0x5354524Bull /* "STRK" */, uint64_t(s.parcelId), uint64_t(s.prefabId), uint64_t(std::llround(double(s.x) * 2.0)),
                       uint64_t(std::llround(double(s.z) * 2.0)), uint64_t(std::llround(double(s.y) * 100.0)), uint64_t(turn));
}

int buildPrefabFor(const ModelCatalog& cat, uint16_t prefabId, uint64_t seed) {
    int best = -1;
    uint64_t bestKey = 0;
    for (size_t i = 0; i < cat.prefabs.size(); ++i) {
        const Prefab& p = cat.prefabs[i];
        if (p.use != Use::Build || p.buildId != int(prefabId)) continue;
        for (uint8_t k = 0; k < std::max<uint8_t>(p.weight, 1); ++k) {
            const uint64_t key = hashCombine(seed, nameHash(p.name), uint64_t(k));
            if (best < 0 || key > bestKey) {
                best = int(i);
                bestKey = key;
            }
        }
    }
    return best;
}

}  // namespace wx::model
