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
    Brace = 11,      // open frame in the x-y plane, braced by both diagonals: trusses, half-timbering, iron frames
    Crenel = 12,     // wall along x crowned by five merlons
    Dormer = 13,     // small gabled dormer, its window towards +z
    Spire = 14,      // eight-sided needle on a collar, with a ring part-way up
    Palisade = 15,   // seven pointed stakes in a row along x
    FinRow = 16,     // ten thin vertical blades across x, standing proud of a facade
    Count = 17,
};

inline constexpr int kArchShapeCount = static_cast<int>(ArchShape::Count);

}  // namespace wx
