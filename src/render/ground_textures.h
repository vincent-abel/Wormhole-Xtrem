// High-resolution ground materials, generated from code at start-up: grass, rock, sand, snow, regolith
// and basalt, each a tileable 1024x1024 colour texture with its relief as a normal map.
#pragma once
#include <epoxy/gl.h>

namespace wx {

constexpr int kGroundLayers = 6;
enum GroundLayer { kGrass = 0, kRock = 1, kSand = 2, kSnow = 3, kRegolith = 4, kBasalt = 5 };

struct GroundTextures {
    GLuint albedo = 0;   // 2D array, RGB = colour variation around mid-grey, A = height
    GLuint normal = 0;   // 2D array, tangent-space normals
};

// Blocking (about half a second on several cores). Needs a current OpenGL context.
GroundTextures makeGroundTextures();

}  // namespace wx
