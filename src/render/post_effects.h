// What is done to the picture between drawing the scene and toning it down for the screen:
//  - ambient occlusion: corners, the feet of walls and the ground under things get less of the sky's
//    light. Measured at half resolution from the scene's depth, blurred without crossing edges, and kept
//    as a factor the picture is multiplied by, strong in the shade and light in the sun;
//  - bloom: the glow round bright lights (windows at night, lamps, the gate), from the brightest pixels,
//    spread over a chain of ever smaller pictures and added back by the tone mapping.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "core/math.h"

namespace wx {

class AmbientOcclusion {
public:
    AmbientOcclusion();
    ~AmbientOcclusion();
    AmbientOcclusion(const AmbientOcclusion&) = delete;
    AmbientOcclusion& operator=(const AmbientOcclusion&) = delete;

    struct View {
        Basis camera;
        double tanHalf = 0.5, aspect = 1.0;   // of the vertical field of view
        double nearKm = 0.0005;               // the projection's near plane (reversed, infinite depth)
        dvec3 sunDir{0, 1, 0};
        double day = 1.0;                     // 0 at night .. 1 by day: how much of the light is the sun's
        double strength = 1.0;
    };
    // Measures the occlusion of the picture whose depth is `depth` (full resolution w x h). Leaves the
    // framebuffer and viewport to the caller.
    void compute(GLuint depth, int width, int height, const View& view);
    // Multiplies the picture `color` (full resolution, its depth `depth`) by the occlusion just measured,
    // taking of the four half-resolution values round each pixel those at its own distance.
    void apply(GLuint color, GLuint depth, int width, int height);
    size_t bytes() const { return size_t(w_) * size_t(h_) * 4u * 2u; }

private:
    void resize(int width, int height);
    int w_ = 0, h_ = 0;
    double nearM_ = 0.5;
    GLuint texA_ = 0, texB_ = 0, fboA_ = 0, fboB_ = 0;
    GLuint aoProgram_ = 0, blurProgram_ = 0, applyProgram_ = 0, vao_ = 0;
    GLuint applyFbo_ = 0, applyTarget_ = 0;
};

class Bloom {
public:
    Bloom();
    ~Bloom();
    Bloom(const Bloom&) = delete;
    Bloom& operator=(const Bloom&) = delete;

    // Builds the glow of the HDR picture `scene` (w x h): what is brighter than `threshold` spreads.
    void compute(GLuint scene, int width, int height, double threshold);
    GLuint result() const { return levels_.empty() ? 0 : levels_[0].tex; }
    size_t bytes() const;

private:
    struct Level {
        GLuint tex = 0, fbo = 0;
        int w = 0, h = 0;
    };
    void resize(int width, int height);
    int w_ = 0, h_ = 0;
    std::vector<Level> levels_;
    GLuint prefilterProgram_ = 0, downProgram_ = 0, upProgram_ = 0, vao_ = 0;
};

}  // namespace wx
