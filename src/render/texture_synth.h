// Tools to generate tileable material textures from code: fast repeating noise, and the packing of the
// result into block-compressed texture arrays (a quarter of the memory of plain RGBA, so the textures
// can be 2048 pixels wide).
#pragma once
#include <epoxy/gl.h>

#include <cstdint>
#include <cstddef>
#include <functional>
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
// A material: `make` builds its noise tables and returns the function of a point of the unit square.
struct MaterialSpec {
    std::function<std::function<Texel(float, float)>()> make;
    float relief;      // how steep the normal map is
    float cavity;      // how much the hollows of the relief are darkened in the colour (0 = not at all)
};
// Two texture arrays with one layer per material, mipmapped and filtered anisotropically:
// albedo: sRGB colour, with the height in alpha; normal: x and y of the tangent-space normal in R and G.
struct MaterialArray {
    GLuint albedo = 0, normal = 0;
};
// Generates a set of materials on all cores, in the background, from the moment it is built. The
// work needs no OpenGL; only upload() does.
class MaterialSynthesis {
public:
    MaterialSynthesis(std::vector<MaterialSpec> specs, int size);
    ~MaterialSynthesis();     // abandons whatever is not finished
    MaterialSynthesis(const MaterialSynthesis&) = delete;
    MaterialSynthesis& operator=(const MaterialSynthesis&) = delete;

    // Waits for the generation to end, then makes texture arrays of `count` layers starting at
    // `first`. Needs a current OpenGL context.
    MaterialArray upload(size_t first, size_t count);

private:
    struct State;
    State* state_;
};

}  // namespace wx
