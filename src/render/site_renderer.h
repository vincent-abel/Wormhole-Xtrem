// Draws a gate site, or a settlement without a gate: its paved ground and, on worlds with a city, the streets and the buildings, in
// physically based materials and with the shadows the buildings cast. The gate itself and what moves on
// the site are drawn by their own renderers, in the right order.
#pragma once
#include <array>
#include <epoxy/gl.h>
#include <memory>
#include <vector>

#include "model/site_dressing.h"
#include "render/arch_meshes.h"
#include "render/crowd_renderer.h"
#include "render/gate_renderer.h"
#include "render/model_renderer.h"
#include "render/site_common.h"

namespace wx {

class SiteRenderer {
public:
    // `assetsDirectory`: where the game's files are (the figures of the crowd); may be empty.
    // `models`: the models on the card, or null when there are none.
    // `withGate`: it may draw a gate city; without, only the settlements that have no gate.
    explicit SiteRenderer(const std::string& assetsDirectory, const std::shared_ptr<ModelGpu>& models = nullptr, bool withGate = true);
    ~SiteRenderer();
    SiteRenderer(const SiteRenderer&) = delete;
    SiteRenderer& operator=(const SiteRenderer&) = delete;

    // `dressing`: the buildings drawn from models instead of the built-in shapes.
    void setSite(const Site& site, const model::SiteDressing& dressing = {});
    void draw(const SiteView& view);
    // The people of `view.pilots` alone, away from the site.
    void drawPilots(const SiteView& view) { crowd_.drawPilots(view); }
    void drawWild(const SiteView& view, const std::vector<WildProp>& things) { crowd_.drawWild(view, things); }
    // The map of the city's roof heights that the shadows read, or 0 when the site has no city.
    GLuint cityHeightTex() const { return site_.city ? cityHeight_ : 0; }

private:
    void use(GLuint program, const SiteView& view) const;

    Site site_;
    std::unique_ptr<GateRenderer> gate_;   // absent from a renderer of settlements
    CrowdRenderer crowd_;
    std::unique_ptr<ModelRenderer> models_;   // absent when there are no models
    ArchMeshLibrary meshes_;
    GLuint groundProgram_ = 0, buildingProgram_ = 0, noise_ = 0;
    GLuint cityHeight_ = 0;      // map of the roof heights over the city, for the shadows
    GLuint groundVao_ = 0, groundVbo_ = 0;
    std::array<GLuint, kArchShapeCount> shapeVaos_{};
    std::array<GLsizei, kArchShapeCount> shapeOffsets_{};
    std::array<GLsizei, kArchShapeCount> shapeCounts_{};
    GLuint buildingVbo_ = 0;
    GLsizei groundCount_ = 0, boxCount_ = 0;

    // The sculpted parts: one mesh per part and per level of detail in one buffer, drawn by one
    // indirect call whose commands pick, part by part, the mesh for the camera's distance.
    struct LoftDraw {
        float x, z, radius, bottom, top;
        GLuint count[2], firstIndex[2];
        GLint baseVertex[2];
    };
    std::vector<LoftDraw> lofts_;
    GLuint loftVao_ = 0, loftVbo_ = 0, loftIbo_ = 0, loftInstances_ = 0, loftCommands_ = 0;
};

}  // namespace wx
