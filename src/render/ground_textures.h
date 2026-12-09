// High-resolution materials, each a tileable 2048-pixel texture with its relief as a normal map:
// generated from code at start-up, or read from the photographed materials of assets/materials.
//  - The natural grounds of the planets: grass, rock, sand, snow, regolith and basalt. Their colour is a
//    variation around mid-grey, to be multiplied by the colour of the place.
//  - What is built: hull plating, concrete, brick, cut stone, asphalt, paving, metal cladding, roof
//    gravel (true colours), and a lawn (a variation around mid-grey, like the natural grounds).
#pragma once
#include <epoxy/gl.h>

namespace wx {

constexpr int kGroundLayers = 6;
enum GroundLayer { kGrass = 0, kRock = 1, kSand = 2, kSnow = 3, kRegolith = 4, kBasalt = 5 };

// The built materials, as the shaders name them. The first nine are generated from code (and are the
// materials of the parcels, src/build/prefabs.h); when the photographed materials of assets/materials
// are there (tools/fetch_assets.py), most of them are replaced by those, and the others are added.
// Without the files, each added one stands in for the nearest generated one.
constexpr int kBuiltLayers = 26;
enum BuiltLayer {
    kHullPlate = 0, kConcrete = 1, kBrick = 2, kStone = 3, kAsphalt = 4, kPaver = 5, kCladding = 6, kRoofGravel = 7, kLawn = 8,
    kConcreteBands = 9, kBrickFactory = 10, kGranite = 11, kCobble = 12, kSetts = 13, kPlaster = 14, kClay = 15, kWood = 16,
    kWoodOld = 17, kRoofTiles = 18, kRoofSlates = 19, kThatch = 20, kDirt = 21, kMud = 22, kStoneBlocks = 23, kRust = 24,
    kCorrugated = 25
};
// Width in metres that one repetition of a built material is meant to cover: texture coordinates are
// the position in metres divided by this, whatever the picture really covers (see kBuiltMaterialGlsl).
constexpr float kBuiltTileM[kBuiltLayers] = {8.0f, 4.8f, 2.56f, 3.0f, 4.0f, 2.4f, 4.8f, 3.0f, 8.0f, 4.8f, 2.56f, 3.0f, 2.0f,
                                             2.0f, 3.0f, 3.0f, 2.0f, 2.0f, 2.5f, 2.5f, 2.5f, 3.0f, 3.0f, 3.0f, 2.4f, 2.4f};

struct GroundTextures {
    GLuint albedo = 0;   // 2D array: RGB = colour (sRGB encoded), A = height
    GLuint normal = 0;   // 2D array: R, G = x and y of the tangent-space normal
};

// Blocking (about a second on several cores). Needs a current OpenGL context.
GroundTextures makeGroundTextures();

// The built materials, shared by everything that uses them: generated at the first call, then kept
// until the program ends.
const GroundTextures& builtTextures();

// GLSL for the shaders that sample the built materials: declares the samplers uAlbedo and uNormalMap
// (needs the site lighting code before it, for uNoise). builtColour and builtBump take a built layer and coordinates in repetitions of kBuiltTileM;
// they find the layer of the texture array, the real size of the picture, and break the repetition of
// the photographed grounds by blending in a second, turned sample. builtPhoto tells whether a layer is
// photographed; builtPhotoAlbedo gives its colour brought to the brightness and hue of a tint, and
// builtRough its roughness (or the fallback for a generated material).
extern const char* const kBuiltMaterialGlsl;
// Sets the uniforms kBuiltMaterialGlsl needs on the program in use (call after builtTextures()).
void setBuiltMaterialUniforms(GLuint program);

}  // namespace wx
