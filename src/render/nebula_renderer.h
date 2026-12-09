// Draws nebulae as volumes: each one is a sphere filled with noise-shaped gas, ray-marched per pixel,
// so it has depth, can hide the stars behind it and can be flown through.
#pragma once
#include <epoxy/gl.h>
#include <vector>

#include "core/math.h"
#include "galaxy/galaxy.h"

namespace wx {

struct NebulaHit {
    size_t index;
    double distance;   // light-years from the ship to the centre
};

class NebulaRenderer {
public:
    NebulaRenderer();
    ~NebulaRenderer();
    NebulaRenderer(const NebulaRenderer&) = delete;
    NebulaRenderer& operator=(const NebulaRenderer&) = delete;

    void draw(const std::vector<Nebula>& nebulae, const dvec3& cam, const Basis& basis, double tanHalfFovY, double aspect,
              double pixelsPerRadian, int viewportW, int viewportH);
    static bool pick(const std::vector<Nebula>& nebulae, const dvec3& cam, const dvec3& ray, double pixelsPerRadian, NebulaHit& out);

private:
    GLuint program_ = 0, noise_ = 0, vao_ = 0;
};

}  // namespace wx
