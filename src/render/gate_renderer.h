// The ring gate of a site: its stepped platform, the ring with the signs of the addresses and the
// seven lock lamps, the dialling console, and the surface of the open gate.
#pragma once
#include <epoxy/gl.h>

#include "render/site_common.h"

namespace wx {

class GateRenderer {
public:
    GateRenderer();
    ~GateRenderer();
    GateRenderer(const GateRenderer&) = delete;
    GateRenderer& operator=(const GateRenderer&) = delete;

    // The solid parts. Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);
    // The surface of the open gate, blended: to be drawn after everything solid on the site.
    void drawSurface(const SiteView& view);

private:
    GLuint propProgram_ = 0, surfaceProgram_ = 0, noise_ = 0;
    GLuint propVao_ = 0, propVbo_ = 0, surfaceVao_ = 0, surfaceVbo_ = 0;
    GLsizei propCount_ = 0, surfaceCount_ = 0;
};

}  // namespace wx
