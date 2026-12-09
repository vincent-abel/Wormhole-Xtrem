// Textures of the gate, generated at start-up: two tileable materials (the dark alloy of the ring and
// the dressed stone of the platform) and the 36 signs cut in relief.
#pragma once
#include <epoxy/gl.h>

namespace wx {

constexpr int kGateAlloyLayer = 0, kGateStoneLayer = 1;
constexpr double kGateSignAspect = 1.5;     // width of a sign's plate over its height

struct GateTextures {
    GLuint albedo = 0;   // 2D array, one layer per material: colour (square root of it) and metalness
    GLuint normal = 0;   // 2D array: normal x and y, roughness, ambient occlusion
    GLuint signs = 0;    // 2D array, one layer per sign: normal x and y, height, depth of the cut
};

// 2048-pixel materials and 384 x 256 signs, with mipmaps and anisotropic filtering.
GateTextures makeGateTextures();

}  // namespace wx
