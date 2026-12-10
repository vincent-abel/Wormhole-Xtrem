// The ring gate of a site: its stepped platform, the ring with its turning band of signs and
// its seven locks, the dialling console, and the surface of the open gate with the eruption that
// forms it and the light it throws on everything around.
#pragma once
#include <epoxy/gl.h>

#include "render/gate_textures.h"
#include "render/site_common.h"

namespace wx {

// Length of the eruption, in metres out of the back of the ring (north, away from the console),
// `age` seconds after the surface formed; negative while the surface swings back towards the
// console before it settles.
double gateJetLengthM(double age);
// Seconds after which the surface is at rest and can be crossed.
constexpr double kGateSettleSeconds = 3.2;

class GateRenderer {
public:
    GateRenderer();
    ~GateRenderer();
    GateRenderer(const GateRenderer&) = delete;
    GateRenderer& operator=(const GateRenderer&) = delete;

    // The solid parts. Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);
    // The open gate: its light on the scene already drawn, then its surface and the spray of its
    // eruption. To be called after everything solid on the site, with the scene's framebuffer bound.
    void drawSurface(const SiteView& view);

private:
    void copyScene(int width, int height);
    double bandShown(const SiteView& view);

    GateTextures textures_;
    GLuint solidProgram_ = 0, surfaceProgram_ = 0, lightProgram_ = 0, sprayProgram_ = 0, noise_ = 0;
    GLuint solidVao_ = 0, solidVbo_ = 0, surfaceVao_ = 0, surfaceVbo_ = 0, emptyVao_ = 0;
    GLsizei solidCount_ = 0, surfaceCount_ = 0;
    // A copy of the scene behind the surface: its colour to refract, its depth to light it.
    GLuint copyFbo_ = 0, copyColor_ = 0, copyDepth_ = 0;
    int copyW_ = 0, copyH_ = 0;
    // The band as it is drawn, which follows the dialling like a heavy wheel (in turns).
    bool bandStarted_ = false;
    double lastTime_ = 0, lastTarget_ = 0, target_ = 0, shown_ = 0, speed_ = 0, grind_ = 0;
};

}  // namespace wx
