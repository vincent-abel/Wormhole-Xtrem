// High-resolution materials, generated from code at start-up, each a tileable 2048-pixel texture with
// its relief as a normal map.
//  - The natural grounds of the planets: grass, rock, sand, snow, regolith and basalt. Their colour is a
//    variation around mid-grey, to be multiplied by the colour of the place.
//  - What is built: hull plating, concrete, brick, cut stone, asphalt, paving, metal cladding, roof
//    gravel (true colours), and a lawn (a variation around mid-grey, like the natural grounds).
#pragma once
#include <epoxy/gl.h>

namespace wx {

constexpr int kGroundLayers = 6;
enum GroundLayer { kGrass = 0, kRock = 1, kSand = 2, kSnow = 3, kRegolith = 4, kBasalt = 5 };

constexpr int kBuiltLayers = 9;
enum BuiltLayer { kHullPlate = 0, kConcrete = 1, kBrick = 2, kStone = 3, kAsphalt = 4, kPaver = 5, kCladding = 6, kRoofGravel = 7, kLawn = 8 };
// Width in metres that one repetition of a built material is meant to cover.
constexpr float kBuiltTileM[kBuiltLayers] = {8.0f, 4.8f, 2.56f, 3.0f, 4.0f, 2.4f, 4.8f, 3.0f, 8.0f};

struct GroundTextures {
    GLuint albedo = 0;   // 2D array: RGB = colour (sRGB encoded), A = height
    GLuint normal = 0;   // 2D array: R, G = x and y of the tangent-space normal
};

// Blocking (about a second on several cores). Needs a current OpenGL context.
GroundTextures makeGroundTextures();

// The built materials, shared by everything that uses them: generated at the first call, then kept
// until the program ends.
const GroundTextures& builtTextures();

}  // namespace wx
