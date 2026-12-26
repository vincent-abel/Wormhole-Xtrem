// The player's ship: a long-range courier built from code, in any of its three designs
// (render/ship_design.h), the modern one (render/ship_modern.cpp), the classic one
// (render/ship_classic.cpp) or the runic one (render/ship_runic.cpp). It is shaded physically (painted plating with a livery, thermal tiles
// underneath, bare metal), its engines throw flames that are drawn as glowing gas, and it is drawn in
// front of the chase camera, round the cockpit or parked.
#pragma once
#include <epoxy/gl.h>

#include <string>
#include <vector>

#include "core/math.h"
#include "render/ship_design.h"

namespace wx {

struct ShipView {
    ShipDesign design = ShipDesign::Modern;   // which of its designs is drawn
    dvec3 positionKm;     // ship's centre relative to the camera
    Basis ship;           // the ship's attitude
    Mat4 viewProj;
    dvec3 sunDir;         // towards the main light
    float sunColor[3];
    double thrust;        // 0..1, push of the engines
    bool hyperspace;      // engines burn blue-white
    double gear;          // 0 = landing gear folded, 1 = down
    double ramp = 0;      // 0 = boarding stairs folded into the hull, 1 = down
    double legM[4] = {};  // how much longer than at rest each leg is, in the order of shipFeet (ShipRest::legM)
    double time = 0;      // seconds, for the lights, the sensor and the flames
    double heat = 0;      // 0..1, glow of the hull rubbing against the air
    bool cockpitOpen = false;   // seen from the pilot's seat: the canopy is left out (CockpitRenderer draws its inside)
    dvec3 velDir{0, 0, -1};   // direction of travel, for that glow
    double air = 0;       // 0 in vacuum .. 1 in thick air: the flames spread in vacuum, and stand as a narrow
                          // jet with shock diamonds in air
    bool enginesOn = true;    // false: shut down (the pilot has left), the nozzles are cold
    dvec3 skyUp{0, 1, 0};     // the surroundings the hull mirrors: which way is up,
    float skyAbove[3] = {0.02f, 0.025f, 0.035f};   // the colour of what is above (space, by default)
    float skyBelow[3] = {0.02f, 0.025f, 0.035f};   // and of what is below
    // Over a city, the towers throw their shadows on the hull: the map of their heights (0: none), and
    // the site it belongs to, its origin given relative to the camera.
    unsigned cityHeightTex = 0;
    dvec3 siteOriginKm, siteEast{1, 0, 0}, siteUp{0, 1, 0}, siteNorth{0, 0, 1};
    // Where it is drawn. Normally into the HDR picture, before the tone mapping, like the rest of the
    // scene: its flames and lights then glow with the picture's bloom, and `bloom` (0 none .. 1 full)
    // says how much of it there is, so that their own halos give way to it. When the picture is remade
    // round the ship afterwards (hyperspace, a black hole's light), it is drawn over the finished
    // picture instead, tone-mapped by itself (`overPicture`).
    bool overPicture = false;
    double bloom = 0;
};

class ShipRenderer {
public:
    explicit ShipRenderer(const std::string& assetsDirectory = {});
    ~ShipRenderer();
    ShipRenderer(const ShipRenderer&) = delete;
    ShipRenderer& operator=(const ShipRenderer&) = delete;

    // Draws into the bound framebuffer, which holds the scene's depth, so mountains can hide the ship:
    // the HDR picture, or the finished one with `overPicture`. While the sun's shadow maps are being drawn
    // (sunShadowState().drawing), only the hull's depth is drawn, from a lighter mesh.
    void draw(const ShipView& view);

private:
    struct GlbBatch {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei indexCount = 0;
        GLuint baseTex = 0, mrTex = 0, normalTex = 0;
        float baseColor[4] = {1, 1, 1, 1};
        float metallic = 0.0f;
        float roughness = 0.5f;
        float normalScale = 1.0f;
        float emissive[3] = {0, 0, 0};
        float emissiveStrength = 1.0f;
        int role = 0;
        bool clearcoat = false;
    };

    // A design as it is drawn: its program (the livery differs), its meshes and its glows.
    struct Look {
        GLuint program = 0, vao = 0, vbo = 0, lampVao = 0, lampVbo = 0;
        GLint first[2] = {0, 0};          // the mesh in full, then a lighter one for a ship seen from far
        GLsizei count[2] = {0, 0}, lampCount = 0;
        GLsizei canopyCount = 0;          // the last vertices of the full mesh: the canopy's glass and struts
        float stairs[4] = {0, 0, 0, 0};   // the stairs' hinge (x, y), their slope when down, the turn that folds them
        float moves[3] = {0, 0, 0};       // the sensor's axis (x, z), and how much the folded stairs shorten
        std::vector<GlbBatch> glbBatches; // AAA PBR GLB mesh batches when assets/models/ship_<design>.glb is present
    };
    bool loadShipGlb(const std::string& path, const char* label, std::vector<GlbBatch>& outBatches);
    void drawGlb(const Look& look, const ShipView& view, const float* shipAxes, bool shadow);
    void drawFlames(const ShipView& view, const float* shipAxes, double burn);
    void drawLamps(const Look& look, const ShipView& view, const float* shipAxes, double burn);

    Look looks_[kShipDesignCount];
    GLuint depthProgram_ = 0, flameProgram_ = 0, streamProgram_ = 0, lampProgram_ = 0, emptyVao_ = 0;
    GLuint glbProgram_ = 0, glbDepthProgram_ = 0;
    GLuint whiteTex_ = 0, flatNormalTex_ = 0;
    std::vector<GLuint> glbTextures_;
    GLuint noise_ = 0, marks_ = 0;
};

}  // namespace wx
