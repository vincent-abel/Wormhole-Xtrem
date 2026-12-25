// The portal of a site: either the Prismatic Arch (asymmetric hexagonal carved basalt monolith with
// crisp golden veins and vertical hexagonal prismatic light curtain) or the Wormhole Relay
// (three oblique ceramic/titanium pylons with cyan coils and a suspended gravitational lensing sphere),
// plus its stepped platform and sleek holographic console.
#pragma once
#include <epoxy/gl.h>

#include <string>
#include <vector>

#include "render/gate_textures.h"
#include "render/site_common.h"

namespace wx {

// Legacy jet length helper retained as zero for the non-eruptive portals.
double gateJetLengthM(double age);

class GateRenderer {
public:
    explicit GateRenderer(const std::string& assetsDirectory = {});
    ~GateRenderer();
    GateRenderer(const GateRenderer&) = delete;
    GateRenderer& operator=(const GateRenderer&) = delete;

    // The solid parts. Expects the depth test set up by the caller (see SiteRenderer::draw).
    void draw(const SiteView& view);
    // The open portal: its light on the scene, then either the hexagonal prismatic light curtain
    // or the suspended gravitational lensing sphere, plus the translucent holographic console panel.
    // To be called after everything solid on the site.
    void drawSurface(const SiteView& view);

private:
    struct GlbBatch {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei indexCount = 0;
        GLuint baseTex = 0, mrTex = 0, normalTex = 0;
        float baseColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        float metallic = 0.0f, roughness = 0.7f, normalScale = 1.0f;
        float emissive[3] = {0.0f, 0.0f, 0.0f};
        float emissiveStrength = 0.0f;
        // 0=basalt, 1=steps, 2=console_stone, 3=titanium, 4=gold_vein, 5=gold_node, 6=lamp, 7=bronze_trim,
        // 8=relay_ceramic, 9=relay_titanium, 10=relay_granite, 11=relay_chrome, 12=relay_coil, 13=relay_copper
        int role = 0;
    };

    void loadGlbAsset(const std::string& path, const char* label, std::vector<GlbBatch>& outBatches);
    void drawGlbBatches(const SiteView& view, const std::vector<GlbBatch>& batches);
    void drawHoloConsole(const SiteView& view);
    void copyScene(int width, int height);

    GateTextures textures_;
    GLuint solidProgram_ = 0, archGlbProgram_ = 0, holoProgram_ = 0;
    GLuint surfaceProgram_ = 0, relaySurfaceProgram_ = 0, relayArcProgram_ = 0, lightProgram_ = 0, noise_ = 0;
    GLuint whiteTex_ = 0, flatNormalTex_ = 0;
    GLuint archVao_ = 0, archVbo_ = 0;
    GLuint holoVao_ = 0, holoVbo_ = 0;
    GLuint relayVao_ = 0, relayVbo_ = 0;
    GLuint surfaceVao_ = 0, surfaceVbo_ = 0;
    GLuint relaySurfaceVao_ = 0, relaySurfaceVbo_ = 0;
    GLuint relayArcVao_ = 0, relayArcVbo_ = 0;
    GLuint emptyVao_ = 0;
    GLsizei archCount_ = 0, holoCount_ = 0, relayCount_ = 0, surfaceCount_ = 0, relaySurfaceCount_ = 0, relayArcCount_ = 0;
    std::vector<GlbBatch> archGlb_;
    std::vector<GlbBatch> relayGlb_;
    std::vector<GLuint> glbTextures_;
    // A copy of the scene behind the portal: its colour to refract, its depth to light it.
    GLuint copyFbo_ = 0, copyColor_ = 0, copyDepth_ = 0;
    int copyW_ = 0, copyH_ = 0;
};

}  // namespace wx
