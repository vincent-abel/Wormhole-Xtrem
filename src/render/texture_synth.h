// Tools to generate tileable material textures from code: fast repeating noise, and the packing of the
// result into block-compressed texture arrays (a quarter of the memory of plain RGBA, so the textures
// can be 2048 pixels wide).
#pragma once
#include <epoxy/gl.h>

#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace wx {

// Smooth noise in [0, 1] that repeats every `period` cells over the unit square.
class Lattice {
public:
    Lattice(uint64_t seed, int period);
    float at(float u, float v) const;
    // The raw value of a cell (no interpolation), for patterns made of whole cells.
    float cell(int x, int y) const { return v_[size_t(wrap(y)) * size_t(p_) + size_t(wrap(x))]; }
    int period() const { return p_; }

private:
    int wrap(int i) const { i %= p_; return i < 0 ? i + p_ : i; }
    int p_;
    std::vector<float> v_;
};

// Several octaves of Lattice noise, each twice as fine as the one before; the result stays in [0, 1].
class Fbm {
public:
    Fbm(uint64_t seed, int period, int octaves, float gain = 0.5f);
    float at(float u, float v) const;

private:
    std::vector<Lattice> octaves_;
    float gain_, norm_;
};

// One random point per cell of a repeating grid: distances to the nearest and second nearest point,
// and a random number that names the nearest one.
class Cells {
public:
    Cells(uint64_t seed, int period);
    void at(float u, float v, float& f1, float& f2, float* id = nullptr) const;

private:
    int p_;
    std::vector<float> px_, py_, id_;
};

struct Texel {
    float r, g, b;     // colour, linear, 0..1
    float height;      // 0..1, the relief the normal map is made from
};
// A material read from pictures, both `size` pixels square, rows from the top: `albedo` holds the colour
// (sRGB) and the roughness in alpha, `normal` the x and y of the tangent-space normal in red and green
// and the ambient occlusion in blue.
struct MaterialPictures {
    int size = 0;
    std::vector<uint8_t> albedo, normal;
};
// A material: `make` builds its noise tables and returns the function of a point of the unit square.
// When `load` is given it is tried first, and `make` (which may then be empty) only if it fails.
struct MaterialSpec {
    std::function<std::function<Texel(float, float)>()> make;
    float relief;      // how steep the normal map is
    float cavity;      // how much the hollows of the relief are darkened in the colour (0 = not at all)
    std::function<bool(MaterialPictures&)> load = {};
    // The name of its entry in the cache on disk (empty: never cached), and the files `load` reads, whose
    // size and date are part of the entry's key.
    std::string cacheName = {};
    std::vector<std::string> sources = {};
};
// What became of a material once made.
struct MaterialInfo {
    bool made = false;        // false: neither loaded nor generated
    bool loaded = false;      // read from pictures (the alpha of its colour is then its roughness)
    int repeats = 1;          // times the picture repeats across the layer, in each direction
    float luminance = 0;      // mean linear luminance of its colour
};
// Two texture arrays with one layer per material, mipmapped and filtered anisotropically:
// albedo: sRGB colour, with the height in alpha; normal: x and y of the tangent-space normal in R and G.
struct MaterialArray {
    GLuint albedo = 0, normal = 0;
};
// Generates a set of materials on all cores, in the background, from the moment it is built. The
// work needs no OpenGL; only upload() does. A material with a cache name is read from the cache on
// disk when an entry made from the same sources by the same code is there, and written to it once made.
class MaterialSynthesis {
public:
    MaterialSynthesis(std::vector<MaterialSpec> specs, int size);
    ~MaterialSynthesis();     // abandons whatever is not finished
    MaterialSynthesis(const MaterialSynthesis&) = delete;
    MaterialSynthesis& operator=(const MaterialSynthesis&) = delete;

    // Waits for these materials to be made (not the others), then makes texture arrays of `count`
    // layers starting at `first`. Needs a current OpenGL context.
    MaterialArray upload(size_t first, size_t count);
    // The same with the materials of this list, in its order (each at most once).
    MaterialArray upload(const std::vector<size_t>& materials);
    // Waits for this material to be made, then tells what became of it.
    MaterialInfo info(size_t material);

private:
    struct State;
    State* state_;
};

}  // namespace wx
