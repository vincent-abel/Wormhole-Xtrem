// A prefab instance put together: each kept reference's model with its kept parts and its transform
// into prefab space, the solid boxes (colliders) and the sockets in prefab space, and the bounds.
#pragma once
#include <cstdint>
#include <vector>

#include "model/choose.h"

namespace wx::model {

struct Placed {
    int model = -1;
    std::vector<int> parts;   // kept part indices
    float xform[12];          // 3x4, row-major: model space -> prefab space
    uint32_t tint = 0xFFFFFFFFu;
};
struct Composed {
    std::vector<Placed> placed;
    std::vector<Box> solids;
    std::vector<Socket> sockets;
    float lo[3]{0, 0, 0}, hi[3]{0, 0, 0};
};

// False when the choice does not fit the prefab (a reference without a model). An instance whose every
// reference was left out composes to nothing (placed empty).
bool composePrefab(const Prefab& p, const ModelCatalog& cat, const Choice& choice, Composed& out);
// A point through a 3x4 transform.
void xformPoint(const float m[12], const float p[3], float out[3]);

}  // namespace wx::model
