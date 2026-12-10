// Autonomous OpenGL renderer for player-placed parcel structures and placement ghost previews.
#pragma once
#include <epoxy/gl.h>

#include <array>
#include <memory>
#include <vector>

#include "build/placement.h"
#include "core/math.h"
#include "render/arch_meshes.h"
#include "render/model_renderer.h"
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
    // `models`: the models on the card, or null. A piece that one of them dresses (model/build_dress.h)
    // is drawn from it, the others from their boxes.
    explicit BuildRenderer(const std::shared_ptr<ModelGpu>& models = nullptr);
    ~BuildRenderer();
    BuildRenderer(const BuildRenderer&) = delete;
    BuildRenderer& operator=(const BuildRenderer&) = delete;

    void setStructures(const std::vector<StructureRecord>& structures);
    void draw(const BuildView& view, const PlacementPreview* ghost = nullptr);

private:
    static void packBuckets(const std::array<std::vector<WorldBox>, kArchShapeCount>& buckets,
                            float ghostMode,
                            std::vector<float>& out,
                            std::array<GLsizei, kArchShapeCount>& offsets,
                            std::array<GLsizei, kArchShapeCount>& counts);

    GLuint program_ = 0;
    GLuint noise_ = 0;
    ArchMeshLibrary meshes_;
    std::array<GLuint, kArchShapeCount> vaos_{};
    GLuint instanceVbo_ = 0;
    std::vector<float> staticData_;
    std::array<GLsizei, kArchShapeCount> staticOffsets_{};
    std::array<GLsizei, kArchShapeCount> staticCounts_{};
    GLsizei staticTotal_ = 0;
    std::shared_ptr<ModelGpu> gpu_;
    std::unique_ptr<ModelRenderer> models_, ghostModel_;   // absent without models
};

}  // namespace wx::build
