// The portal of a site: either the Prismatic Arch (asymmetric hexagonal carved basalt monolith with
// crisp golden veins and vertical hexagonal prismatic light curtain) or the Wormhole Relay
// (three oblique ceramic/titanium pylons with cyan coils and a suspended gravitational lensing sphere),
// plus its stepped platform and sleek holographic console.
#pragma once
#include <epoxy/gl.h>

#include "render/gate_textures.h"
#include "render/site_common.h"

namespace wx {

// Legacy jet length helper retained as zero for the non-eruptive portals.
double gateJetLengthM(double age);

class GateRenderer {
public:
    GateRenderer();
    ~GateRenderer();
    GateRenderer(const GateRenderer&) = delete;
    GateRenderer& operator=(const GateRenderer&) = delete;

    // The solid parts. Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);
    // The open portal: its light on the scene, then either the hexagonal prismatic light curtain
    // or the suspended gravitational lensing sphere. To be called after everything solid on the site.
    void drawSurface(const SiteView& view);

private:
    void copyScene(int width, int height);

    GateTextures textures_;
    GLuint solidProgram_ = 0, surfaceProgram_ = 0, relaySurfaceProgram_ = 0, lightProgram_ = 0, noise_ = 0;
    GLuint archVao_ = 0, archVbo_ = 0;
    GLuint relayVao_ = 0, relayVbo_ = 0;
    GLuint surfaceVao_ = 0, surfaceVbo_ = 0;
    GLuint relaySurfaceVao_ = 0, relaySurfaceVbo_ = 0;
    GLuint emptyVao_ = 0;
    GLsizei archCount_ = 0, relayCount_ = 0, surfaceCount_ = 0, relaySurfaceCount_ = 0;
    // A copy of the scene behind the portal: its colour to refract, its depth to light it.
    GLuint copyFbo_ = 0, copyColor_ = 0, copyDepth_ = 0;
    int copyW_ = 0, copyH_ = 0;
};

}  // namespace wx
