// Autonomous OpenGL renderer for player-placed parcel structures and placement ghost previews.
#pragma once
#include <epoxy/gl.h>

#include <vector>

#include "build/placement.h"
#include "core/math.h"
#include "world/types.h"

namespace wx::build {

struct BuildView {
    dvec3 originKm;
    dvec3 east{1, 0, 0}, up{0, 1, 0}, north{0, 0, 1};
    Mat4 viewProj;
    dvec3 sunDir{0, 1, 0};
    float sunColor[3] = {1.0f, 0.98f, 0.95f};
    float skyColor[3] = {0.25f, 0.40f, 0.65f};
    double time = 0.0;
    unsigned cityHeightTex = 0;
};

class BuildRenderer {
public:
    BuildRenderer();
    ~BuildRenderer();
    BuildRenderer(const BuildRenderer&) = delete;
    BuildRenderer& operator=(const BuildRenderer&) = delete;

    void setStructures(const std::vector<StructureRecord>& structures);
    void draw(const BuildView& view, const PlacementPreview* ghost = nullptr);

private:
    static void appendBoxes(const std::vector<WorldBox>& boxes, float ghostMode, std::vector<float>& out);

    GLuint program_ = 0;
    GLuint noise_ = 0;
    GLuint vao_ = 0, cubeVbo_ = 0, instanceVbo_ = 0;
    std::vector<float> staticData_;
    GLsizei staticCount_ = 0;
};

}  // namespace wx::build
