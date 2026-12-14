// Draws a gate site, or a settlement without a gate: its paved ground and, on worlds with a city, the streets and the buildings, in
// physically based materials and with the shadows the buildings cast. The gate itself and what moves on
// the site are drawn by their own renderers, in the right order.
#pragma once
#include <array>
#include <epoxy/gl.h>
#include <memory>
#include <vector>

#include "model/draw_list.h"
#include "model/site_dressing.h"
#include "planet/alien_parts.h"
#include "render/arch_meshes.h"
#include "render/crowd_renderer.h"
#include "render/gate_renderer.h"
#include "render/model_renderer.h"
#include "render/site_common.h"

namespace wx {

// The sculpted parts: one mesh per part and per level of detail in one buffer, drawn by one
// indirect call whose commands pick, part by part, the mesh for the camera's distance.
struct SiteLoftDraw {
    float x, z, radius, bottom, top;
    GLuint count[2], firstIndex[2];
    GLint baseVertex[2];
};
// What SiteRenderer::setSite works out before it gives the GPU anything: the instances of the parts,
// the meshes of the sculpted ones, the map of the roofs and that of the lanes. Made on any thread.
struct SiteMesh {
    Site site;
    model::SiteDressing dressing;
    std::array<std::vector<float>, kArchShapeCount> buckets;
    int boxCount = 0;
    std::vector<float> loftInstances;
    std::vector<LoftVertex> loftVerts;
    std::vector<uint32_t> loftIndices;
    std::vector<SiteLoftDraw> lofts;
    std::vector<model::ModelInstance> instances;
    std::vector<float> heights;
    bool hasHeights = false;
    std::vector<float> laneMap;
    float laneHalfM = 0;
    std::vector<AlienLight> lights;   // of another people's streets, whose pools the ground draws
    AlienLightMap lightMap;           // and those pools added up, for the ground and the air from afar
    AlienLightGrid lightGrid;         // and the few that reach each cell of the ground, for it to draw near
};

class SiteRenderer {
public:
    // `assetsDirectory`: where the game's files are (the figures of the crowd); may be empty.
    // `models`: the models on the card, or null when there are none.
    // `withGate`: it may draw a gate city; without, only the settlements that have no gate.
    // `withCrowd`: it has people of its own; without, draw() is given those of another, or none.
    explicit SiteRenderer(const std::string& assetsDirectory, const std::shared_ptr<ModelGpu>& models = nullptr, bool withGate = true,
                          bool withCrowd = true);
    ~SiteRenderer();
    SiteRenderer(const SiteRenderer&) = delete;
    SiteRenderer& operator=(const SiteRenderer&) = delete;

    // `dressing`: the buildings drawn from models instead of the built-in shapes.
    void setSite(const Site& site, const model::SiteDressing& dressing = {});
    // The calls of the folk of another people in its own crowd since the last time.
    void takeFolkCues(std::vector<FolkCue>& out) {
        if (crowd_) crowd_->takeFolkCues(out);
    }
    // The same in two steps: the work, on any thread, then what goes to the GPU.
    static std::shared_ptr<SiteMesh> prepare(const Site& site, const model::SiteDressing& dressing = {});
    void setSite(const SiteMesh& mesh);
    // `people`: the crowd to draw in place of its own.
    void draw(const SiteView& view, CrowdRenderer* people = nullptr);
    // How far its walking people moved on the screen since the last frame (CrowdRenderer::drawMotion()).
    void drawMotion() {
        if (crowd_) crowd_->drawMotion();
    }
    // The people of `view.pilots` alone, away from the site.
    void drawPilots(const SiteView& view) {
        if (crowd_) crowd_->drawPilots(view);
    }
    void drawWild(const SiteView& view, const std::vector<WildProp>& things) {
        if (crowd_) crowd_->drawWild(view, things);
    }
    // The far forest's trees read from files, binned and kept on the GPU (PlazaLifeRenderer::setWildFar).
    void setWildFar(const std::vector<WildFarProp>& trees) {
        if (crowd_) crowd_->setWildFar(trees);
    }
    void drawWildFar(const SiteView& view, const WildFarReach& reach) {
        if (crowd_) crowd_->drawWildFar(view, reach);
    }
    // The map of the city's roof heights that the shadows read, or 0 when the site has no city.
    GLuint cityHeightTex() const { return site_.city ? cityHeight_ : 0; }

private:
    void use(GLuint program, const SiteView& view) const;

    Site site_;
    std::unique_ptr<GateRenderer> gate_;   // absent from a renderer of settlements
    std::unique_ptr<CrowdRenderer> crowd_;   // absent from a renderer that borrows another's
    std::unique_ptr<ModelRenderer> models_;   // absent when there are no models
    ArchMeshLibrary meshes_;
    GLuint groundProgram_ = 0, buildingProgram_ = 0, noise_ = 0;
    GLuint cityHeight_ = 0;      // map of the roof heights over the city, for the shadows
    float cityTopM_ = 330;       // the highest point of that map
    GLuint laneMap_ = 0;         // distance to the nearest lane of a village, over a square laneHalfM_ round it
    float laneHalfM_ = 0;
    std::vector<AlienLight> lights_;
    GLuint lightMap_ = 0;        // their pools added up (alienLightMap), or 0
    float lightMapHalfM_ = 0;
    int lightMapSize_ = 0;
    GLuint lightCells_ = 0, lightData_ = 0;   // the grid of the lights near each cell (alienLightGrid) and the lights, or 0
    float lightCellM_ = 8, lightCellHalfM_ = 0;
    int lightCellCount_ = 0;
    GLuint groundVao_ = 0, groundVbo_ = 0;
    std::array<GLuint, kArchShapeCount> shapeVaos_{};
    std::array<GLsizei, kArchShapeCount> shapeOffsets_{};
    std::array<GLsizei, kArchShapeCount> shapeCounts_{};
    GLuint buildingVbo_ = 0;
    GLsizei groundCount_ = 0, boxCount_ = 0;

    std::vector<SiteLoftDraw> lofts_;
    GLuint loftVao_ = 0, loftVbo_ = 0, loftIbo_ = 0, loftInstances_ = 0, loftCommands_ = 0;
};

}  // namespace wx
