// The inside of the player's ship, seen from the pilot's seat (kCockpitEye in render/ship_design.h):
// the canopy on the hull's back, in the ship's livery (white satin frame, graphite panels, orange
// accents), each design with its own: the classic's framed one, the modern's bubble, the
// runic's room of carved alloy (render/cockpit_runic.cpp). Its mesh is built
// by render/cockpit_mesh.cpp: the canopy's members and glass, a padded dashboard that wraps round the
// pilot with three displays that show the flight (drawn every frame into a texture, with the lit
// legends of the keys), banks of keys, switches and knobs, side consoles with the throttle and the
// stick, a seat, a door behind. The sun comes in through the glass and the members throw their
// shadows; at night and in space the screens, the keys, strips of accent light and the cabin's lamps
// are what lights the room.
#pragma once
#include <epoxy/gl.h>

#include <string>
#include <vector>

#include "core/math.h"
#include "render/ship_renderer.h"

namespace wx {

class TextRenderer;

// What the screens of the dashboard show. The texts are ready to print.
struct CockpitInstruments {
    std::string speedText;            // "12 km/s"
    double speedFraction = 0;         // 0..1 along the scale of speeds
    bool speedAlert = false;          // faster than light
    double throttle = 1;              // the factor the pilot has set
    double thrust = 0;                // 0..1, push of the engines
    std::string rangeTitle;           // "ALT" or "RANGE"
    std::string rangeText;            // "1.8 m"
    double rangeFraction = 0;         // 0..1 along the scale of distances
    bool rangeAlert = false;          // about to touch the ground
    std::string driveText;            // "HYPERDRIVE READY"
    double driveProgress = -1;        // 0..1 while the drive charges or runs, negative otherwise
    bool driveBusy = false;           // charging, in hyperspace or out of order
    std::string driveHint;            // what the jump key does now ("J  JUMP TO TARGET"), or more on the drive
    std::string targetText;           // "TARGET  name  distance", or what to do without one
    bool hasTarget = false;
    double pitch = 0, roll = 0;       // radians, against the ground below or the plane of the galaxy
    bool ground = false;              // the horizon is that of a world below
    double heading = 0;               // radians from north towards east
    bool gearDown = false, landed = false, warning = false;
    double time = 0;                  // seconds, for what blinks and for the graphs of the last moments
};

struct CockpitView {
    ShipView ship;            // the ship as it is lit this frame; its viewProj and position are not used
    Basis camera;             // the view, which the pilot may turn away from the bow
    double fovY = 1.0, aspect = 1.0;
    dvec3 headM;              // the eyes away from their place of rest, metres in the ship's axes (z aft)
    double sunVisible = 1.0;  // share of the star's light that reaches the ship: 0 in the shadow of a world
    double stickRoll = 0, stickPitch = 0;   // -1..1, where the pilot holds the stick
    GLuint pictureFbo = 0;    // where the finished picture is, with a depth buffer the cockpit may clear
    int width = 0, height = 0;
};

class CockpitRenderer {
public:
    explicit CockpitRenderer(const std::string& assetsDirectory = {});
    ~CockpitRenderer();
    CockpitRenderer(const CockpitRenderer&) = delete;
    CockpitRenderer& operator=(const CockpitRenderer&) = delete;

    // Draws the screens of the dashboard into their texture. Leaves that texture's framebuffer bound.
    void drawInstruments(TextRenderer& text, const CockpitInstruments& data);
    // Draws the cockpit over the finished picture: everything already drawn is outside the glass.
    void draw(const CockpitView& view);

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

    // The room of each design, one after the other in the buffer.
    struct Room {
        GLint solidFirst = 0, glassFirst = 0;
        GLsizei solidCount = 0, glassCount = 0;
        std::vector<float> lightAt, accentColor;   // the lamps of the room: the screens first, then the accent strips
        std::vector<float> struts;                 // a bubble canopy's members, for their shadows (empty: panes)
        std::vector<GlbBatch> glbBatches;          // AAA PBR GLB interior batches when assets/models/cockpit_<design>.glb is present
    };
    bool loadCockpitGlb(const std::string& path, const char* label, std::vector<GlbBatch>& outBatches);

    Room rooms_[kShipDesignCount];
    GLuint program_ = 0, glbProgram_ = 0, glbGlassProgram_ = 0, glassProgram_ = 0, towersProgram_ = 0, vao_ = 0, vbo_ = 0;
    GLuint whiteTex_ = 0, flatNormalTex_ = 0;
    std::vector<GLuint> glbTextures_;
    GLuint instrumentFbo_ = 0, instrumentTex_ = 0, dirtTex_ = 0, towersFbo_ = 0, towersTex_ = 0;
    double lastTime_ = -1, hyper_ = 0;     // 0..1, how much of the light is that of the tunnel
    // What the screens' graphs show: the speed and the range of the last moments, one sample a step.
    std::vector<float> speedHistory_, rangeHistory_;
    double lastSample_ = -1;
};

}  // namespace wx
