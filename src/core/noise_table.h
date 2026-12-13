// The table of lattice noise that the shaders read as a tiling 3D texture (makeNoiseTexture3D), and the
// same read on the CPU, filtered as the texture is, so that what the CPU decides from the noise (where
// the ground shows sand or grass) agrees with what the shaders draw.
#pragma once
#include <cstdint>
#include <vector>

#include "core/math.h"

namespace wx {

constexpr int kNoiseTableSize = 64;   // values per side; the table tiles
// kNoiseTableSize^3 values, x fastest.
const std::vector<uint8_t>& noiseTable();
// The table at `p` (one unit per repetition), with trilinear filtering and wrapping, 0..1: what
// texture(uNoise, p).r gives where the texture is not minified.
double noiseTableAt(const dvec3& p);

}  // namespace wx
