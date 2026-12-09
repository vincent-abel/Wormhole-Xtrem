#pragma once

#include <cstdint>

namespace wx {

// Shared 3D architectural primitive shapes used by both modular prefabs and
// era-specific NPC cities. Every primitive fits in local bounds
// x in [-1, 1], y in [0, 1], z in [-1, 1], scaled by (halfW, top - bottom, halfD).
enum class ArchShape : uint8_t {
    BevelBox = 0,
    TaperBox = 1,
    SlantRoof = 2,
    GableRoof = 3,
    HipRoof = 4,
    Cone = 5,
    Cylinder = 6,
    Dome = 7,
    Arch = 8,
    Sawtooth = 9,
    Foliage = 10,
    Count = 11,
};

inline constexpr int kArchShapeCount = static_cast<int>(ArchShape::Count);

}  // namespace wx
