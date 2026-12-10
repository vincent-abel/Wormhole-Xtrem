// The scanner seen in space: the spheres of the probes of a formation, the spheres of uncertainty
// round the signatures they found, and the reach of the directional scanner. They are drawn as thin
// glowing circles over the finished picture, before the cockpit and the HUD, without depth: like the
// HUD they show what the instruments know, not things that stand in space.
//
// The spheres may be light-years across and light-years away. Each point of a circle is sent to the
// card as its direction from the camera only (at one kilometre), which projects to the same place on
// the screen and keeps the floats of the card exact whatever the distance.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "core/math.h"

namespace wx {

struct ScanSphere {
    dvec3 centreKm;           // relative to the camera
    double radiusKm = 0;
    float rgba[4] = {0.4f, 0.9f, 1.0f, 0.5f};
    bool limbOnly = false;    // only its outline as seen from the camera, not its three great circles
};

struct ScanView {
    Mat4 viewProj;
    Basis camera;
    std::vector<ScanSphere> spheres;
};

class ScanRenderer {
public:
    ScanRenderer();
    ~ScanRenderer();
    ScanRenderer(const ScanRenderer&) = delete;
    ScanRenderer& operator=(const ScanRenderer&) = delete;

    // Draws into the bound framebuffer, which holds the finished picture.
    void draw(const ScanView& view);

private:
    GLuint program_ = 0, vao_ = 0, vbo_ = 0;
    size_t capacity_ = 0;
    std::vector<float> vertices_;
};

}  // namespace wx
