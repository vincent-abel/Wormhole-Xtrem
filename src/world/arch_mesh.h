// The triangles of the architectural primitives, built on the CPU. Every vertex fits in
// x in [-1, 1], y in [0, 1], z in [-1, 1]; an instance scales them by (halfW, top - bottom, halfD).
#pragma once

#include <vector>

#include "world/arch_shape.h"

namespace wx {

struct ArchVertex {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
};

// Unindexed triangles, 6 floats per vertex, wound counter-clockwise seen from outside.
std::vector<ArchVertex> generateArchMesh(ArchShape shape);

}  // namespace wx
