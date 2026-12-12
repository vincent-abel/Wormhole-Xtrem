// What walkers do to the water they stand or swim in: rings that spread on the surface from each step
// and stroke, the foam where a hand or a body went in, and the drops a splash throws up. Laid over the
// water of the planet's ground, against the scene's depth.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "core/math.h"

namespace wx {

struct Ripple {
    dvec3 atKm;               // on the surface, relative to the camera
    dvec3 up{0, 1, 0};        // away from the planet there
    double age = 0;           // seconds
    float strength = 1;       // 0..1
    float seed = 0;           // 0..1
    bool splash = false;      // drops fly up from it
};

struct RippleView {
    Mat4 viewProj;
    Basis camera;
    dvec3 sunDir;
    float sunColor[3] = {1, 1, 1};
    float skyColor[3] = {0.3f, 0.45f, 0.7f};   // as the air lights the ground there
    std::vector<Ripple> ripples;
};

class RippleRenderer {
public:
    static constexpr double kLifeSeconds = 3.2;     // an older ripple shows nothing

    RippleRenderer();
    ~RippleRenderer();
    RippleRenderer(const RippleRenderer&) = delete;
    RippleRenderer& operator=(const RippleRenderer&) = delete;

    // Draws into the bound framebuffer, whose depth is the scene's.
    void draw(const RippleView& view);

private:
    GLuint ringProgram_ = 0, dropProgram_ = 0, vao_ = 0, instances_ = 0;
};

}  // namespace wx
