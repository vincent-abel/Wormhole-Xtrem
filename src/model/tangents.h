// Tangents for normal mapping when a file has none: per-vertex accumulation of each triangle's UV
// directions (Lengyel), made orthogonal to the normal, w = the handedness of the UV mapping (+1 or -1)
// as glTF defines it: w (normal x tangent) points up the picture, against V.
#pragma once
#include "model/gltf.h"

namespace wx::model {

// Fills p.tan (xyzw per vertex). Needs positions, normals and uv0; does nothing without them.
void generateTangents(GltfPrimitive& p);

}  // namespace wx::model
