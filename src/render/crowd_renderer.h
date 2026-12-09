// What moves in a city: the people who walk its streets and plaza or stand there, the aircars that
// fly over them, and the small life of the plaza. All of it throws shadows on the ground.
#pragma once
#include <epoxy/gl.h>

#include <memory>
#include <vector>

#include "render/figure_mesh.h"
#include "render/site_common.h"

namespace wx {

class TrafficRenderer;
class PlazaLifeRenderer;

class CrowdRenderer {
public:
    CrowdRenderer();
    ~CrowdRenderer();
    CrowdRenderer(const CrowdRenderer&) = delete;
    CrowdRenderer& operator=(const CrowdRenderer&) = delete;

    void setSite(const Site& site);
    // Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);

    // Counts of the last frame, for measurements.
    int peopleDrawn() const { return peopleDrawn_; }

private:
    struct FigureBuffers {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei count = 0;
    };
    struct Group {
        int row0 = 0, count = 0;
    };
    void updatePeople(const SiteView& view);
    void drawPeople(const SiteView& view, bool shadows);

    Site site_;
    GLuint peopleProgram_ = 0, screenProgram_ = 0, noise_ = 0, boneTexture_ = 0, emptyVao_ = 0;
    FigureBuffers figures_[kFigureVariants][kFigureLods];
    Group groups_[kFigureVariants][kFigureLods];
    std::vector<float> rows_;
    int peopleDrawn_ = 0;
    std::unique_ptr<TrafficRenderer> traffic_;
    std::unique_ptr<PlazaLifeRenderer> life_;
};

}  // namespace wx
