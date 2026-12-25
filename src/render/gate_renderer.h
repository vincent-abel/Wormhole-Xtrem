// The Prismatic Arch of a site: its stepped platform, the asymmetric hexagonal monolith arch with
// carved dark stone and glowing golden/amber veins, the flat stone/glass console, and the vertical
// golden/amber prismatic light curtain of the open arch.
#pragma once
#include <epoxy/gl.h>

#include "render/gate_textures.h"
#include "render/site_common.h"

namespace wx {

// Legacy jet length helper retained as zero for the non-eruptive Prismatic Arch.
double gateJetLengthM(double age);

class GateRenderer {
public:
    GateRenderer();
    ~GateRenderer();
    GateRenderer(const GateRenderer&) = delete;
    GateRenderer& operator=(const GateRenderer&) = delete;

    // The solid parts. Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);
    // The open arch: its golden prismatic light on the scene, then the vertical light curtain.
    // To be called after everything solid on the site, with the scene's framebuffer bound.
    void drawSurface(const SiteView& view);

private:
    void copyScene(int width, int height);

    GateTextures textures_;
    GLuint solidProgram_ = 0, surfaceProgram_ = 0, lightProgram_ = 0, noise_ = 0;
    GLuint solidVao_ = 0, solidVbo_ = 0, surfaceVao_ = 0, surfaceVbo_ = 0, emptyVao_ = 0;
    GLsizei solidCount_ = 0, surfaceCount_ = 0;
    // A copy of the scene behind the light curtain: its colour to refract, its depth to light it.
    GLuint copyFbo_ = 0, copyColor_ = 0, copyDepth_ = 0;
    int copyW_ = 0, copyH_ = 0;
};

}  // namespace wx
