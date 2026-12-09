// What moves in a city: the people who walk its streets and plaza, and the aircars that fly over them.
#pragma once
#include <epoxy/gl.h>

#include "render/site_common.h"

namespace wx {

class CrowdRenderer {
public:
    CrowdRenderer();
    ~CrowdRenderer();
    CrowdRenderer(const CrowdRenderer&) = delete;
    CrowdRenderer& operator=(const CrowdRenderer&) = delete;

    void setSite(const Site& site);
    // Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);

private:
    Site site_;
    GLuint peopleProgram_ = 0, craftProgram_ = 0, noise_ = 0;
    GLuint figureVao_ = 0, figureVbo_ = 0, peopleVbo_ = 0;
    GLuint craftVao_ = 0, craftVbo_ = 0, craftInstanceVbo_ = 0;
    GLsizei figureCount_ = 0, craftCount_ = 0;
};

}  // namespace wx
