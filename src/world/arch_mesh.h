// The triangles of the architectural primitives, built on the CPU. Every vertex fits in
// x in [-1, 1], y in [0, 1], z in [-1, 1]; an instance scales them by (halfW, top - bottom, halfD).
#pragma once

#include <cstdint>
#include <vector>

#include "world/arch_shape.h"

namespace wx {

struct ArchVertex {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
};

// Unindexed triangles, 6 floats per vertex, wound counter-clockwise seen from outside.
std::vector<ArchVertex> generateArchMesh(ArchShape shape);

// A sculpted building part, built as a mesh of its own instead of a scaled primitive: an outline
// lofted up its height. The outline is a superellipse inside the part's (halfW, halfD) box, so it
// never leaves the footprint the collisions know: exponent 2 is an ellipse, 4 a soft square, 10 a
// rectangle with rounded corners. Over [loftBottom, loftTop] the outline shrinks to `taper`, swells by
// `bulge` at mid-height and turns by `twist`; a part outside that range keeps its end values.
enum class LoftKind : uint8_t {
    None = 0,   // the part is a scaled primitive
    Body = 1,   // walls round the outline, closed by a flat roof
    Band = 2,   // a slab that runs round the outline, `out` metres proud of it: ledges, cornices
};
struct LoftSpec {
    LoftKind kind = LoftKind::None;
    float exponent = 2.0f;
    float taper = 1.0f, bulge = 0.0f, twist = 0.0f;
    float loftBottom = 0.0f, loftTop = 1.0f;
    float out = 0.0f;
};

// A vertex of a loft, in metres in the part's own frame (x along its yaw, y up, z across). `u` runs
// round the outline in metres, in the direction of cross(up, normal); `len` is the outline's length.
struct LoftVertex {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
    float u = 0.0f, len = 1.0f;
};

// The mesh of a loft part of half sizes (halfW, halfD) between bottom and top, as indexed triangles
// wound counter-clockwise seen from outside. `lod` 0 is the full mesh, 1 a coarse one for distance.
void buildLoftMesh(const LoftSpec& spec, float halfW, float halfD, float bottom, float top, int lod,
                   std::vector<LoftVertex>& vertices, std::vector<uint32_t>& indices);

}  // namespace wx
