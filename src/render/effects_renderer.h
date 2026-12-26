// What makes the ship's motion visible, besides its flames, which are drawn with the ship: the
// shimmer of hot air behind the nozzles, the dust or spray its engines raise near the ground, and the
// plasma that wraps it when it enters an atmosphere fast. All of it is made of soft patches drawn
// over the finished picture, after the ship, against the scene's depth; nothing is stored from one
// frame to the next.
#pragma once
#include <epoxy/gl.h>

#include "core/math.h"
#include "render/ship_design.h"

namespace wx {

struct EffectsView {
    Mat4 viewProj;
    Basis camera;             // the camera's axes: patches face it
    dvec3 shipKm;             // the ship's centre, relative to the camera
    Basis ship;               // the ship's attitude
    dvec3 nozzleM[kMaxShipEngines];   // where the engines end, in the ship's frame (x right, y up, bow towards -z), metres
    int nozzles = 0;                  // how many of them there are
    double thrust = 0;        // 0..1
    bool hyperspace = false;
    double heat = 0;          // 0..1, friction of the air
    dvec3 velDir{0, 0, -1};   // direction of travel
    double time = 0;
    // The ground under the ship, when it is near enough to be blown about.
    double dust = 0;          // 0 none .. 1 the ship hovers just above it with its engines on
    bool wet = false;            // it is spray off water that the engines raise, not dust
    dvec3 groundKm;           // the point under the ship, relative to the camera
    dvec3 up{0, 1, 0};        // away from the planet there
    float dustColor[3] = {0.5f, 0.45f, 0.4f};   // as it looks in the light of the moment
    double air = 0;           // 0 in vacuum .. 1 in thick air: hot gas only shimmers in air
    GLuint pictureFbo = 0;    // the framebuffer being drawn into, whose colour the shimmer bends
    int width = 0, height = 0;

    // Camera-local biome atmospheric weather motes near a planet's surface (on foot / low flight).
    enum class MoteKind : uint8_t { None, Embers, Dust, Snow, Pollen, Mist };
    MoteKind motes = MoteKind::None;
    double moteAmount = 0;    // 0..1 (fades smoothly with altitude)
    dvec3 camWorldKm;         // camera position in planet-centred frame (km), for world-anchored wrapping
    dvec3 moteUp{0, 1, 0};    // local vertical away from the planet
    float moteTint[3] = {1.0f, 1.0f, 1.0f};   // sunlit/ambient colour tint for non-emissive motes
};

class EffectsRenderer {
public:
    EffectsRenderer();
    ~EffectsRenderer();
    EffectsRenderer(const EffectsRenderer&) = delete;
    EffectsRenderer& operator=(const EffectsRenderer&) = delete;

    // Draws into the bound framebuffer, which holds the finished picture and the scene's depth.
    void draw(const EffectsView& view);

private:
    void particles(const EffectsView& view, int kind, int count, const dvec3& originKm, const dvec3 axes[3], const float color[3], double amount, double extent);
    void drawMotes(const EffectsView& view);

    GLuint particleProgram_ = 0, shimmerProgram_ = 0, moteProgram_ = 0, noise_ = 0, vao_ = 0;
    GLuint copyFbo_ = 0, copyTexture_ = 0;
    int copyW_ = 0, copyH_ = 0;
};

}  // namespace wx
