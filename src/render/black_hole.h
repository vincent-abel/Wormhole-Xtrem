// Black hole: bends the finished picture around the hole by integrating the path of light for each
// pixel, which gives the shadow, the photon ring, the lensed stars and an accretion disk that wraps
// over and under the hole.
#pragma once
#include <epoxy/gl.h>

#include "core/math.h"

namespace wx {

struct BlackHoleView {
    dvec3 camRs;          // camera position relative to the hole, in Schwarzschild radii
    Basis basis;
    double tanHalfFovY;
    double aspect;
    dvec3 diskNormal;     // axis of the accretion disk
    double time;          // seconds, animates the disk
    double whiteout;      // 0..1, the flash at the end of a fall
};

class BlackHoleRenderer {
public:
    BlackHoleRenderer();
    ~BlackHoleRenderer();
    BlackHoleRenderer(const BlackHoleRenderer&) = delete;
    BlackHoleRenderer& operator=(const BlackHoleRenderer&) = delete;

    // Reads the scene from `sceneTexture` and draws the lensed result into the bound framebuffer.
    void apply(GLuint sceneTexture, const BlackHoleView& view);

private:
    GLuint program_ = 0, vao_ = 0;
};

}  // namespace wx
