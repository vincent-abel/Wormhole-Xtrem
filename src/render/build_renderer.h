// Autonomous OpenGL renderer for player-placed parcel structures and placement ghost previews.
#pragma once
#include <epoxy/gl.h>

#include <array>
#include <memory>
#include <string>
#include <unordered_map>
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
    // is drawn from it; outpost prefabs (0..11) use their PBR .glb assets when present in
    // `assetsDirectory`, with automatic fallback to procedural boxes.
    explicit BuildRenderer(const std::shared_ptr<ModelGpu>& models = nullptr,
                           const std::string& assetsDirectory = {});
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

    struct HeroGlbBatch {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei indexCount = 0;
        GLuint baseTex = 0, mrTex = 0, normalTex = 0;
        float baseColor[4] = {1, 1, 1, 1};
        float metallic = 0.0f;
        float roughness = 0.7f;
        float normalScale = 1.0f;
        float emissive[3] = {0, 0, 0};
        float emissiveStrength = 1.0f;
        int role = 0;  // 0 pbr, 1 glass, 2 cyan emissive, 3 amber emissive, 4 ceramic (tintable), 5 holo, 6 foliage, 7 crystal
    };
    struct HeroInstance {
        uint16_t prefabId = 0;
        float x = 0, y = 0, z = 0;
        float cosYaw = 1, sinYaw = 0;
        float scale = 1;
        float tint[4] = {1, 1, 1, 1};
    };

    void loadHeroGlb(uint16_t prefabId, const std::string& path, const char* label);

    GLuint program_ = 0;
    GLuint glbProgram_ = 0;
    GLuint noise_ = 0;
    GLuint whiteTex_ = 0;
    GLuint flatNormalTex_ = 0;
    ArchMeshLibrary meshes_;
    std::array<GLuint, kArchShapeCount> vaos_{};
    GLuint instanceVbo_ = 0;
    std::vector<float> staticData_;
    std::array<GLsizei, kArchShapeCount> staticOffsets_{};
    std::array<GLsizei, kArchShapeCount> staticCounts_{};
    GLsizei staticTotal_ = 0;
    std::unordered_map<uint16_t, std::vector<HeroGlbBatch>> heroGlbs_;
    std::vector<GLuint> glbTextures_;
    std::vector<HeroInstance> heroInstances_;
    std::shared_ptr<ModelGpu> gpu_;
    std::unique_ptr<ModelRenderer> models_, ghostModel_;   // absent without models
};

}  // namespace wx::build
