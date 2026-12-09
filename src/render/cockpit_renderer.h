// The inside of the player's ship, seen from the pilot's seat (kCockpitEye in render/ship_renderer.h):
// the glazed canopy on the hull's back, built from code like the hull and clad in the
// same plating. A canopy of struts and glass, a dashboard under a glare shield with three screens that
// show the flight (drawn every frame into a texture), side consoles with the throttle and the stick, a
// seat, a door behind. The sun comes in through the panes and the struts throw their shadows; at night
// and in space the screens, the keys and two strips of lamps are what lights the room.
#pragma once
#include <epoxy/gl.h>

#include <string>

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
    CockpitRenderer();
    ~CockpitRenderer();
    CockpitRenderer(const CockpitRenderer&) = delete;
    CockpitRenderer& operator=(const CockpitRenderer&) = delete;

    // Draws the screens of the dashboard into their texture. Leaves that texture's framebuffer bound.
    void drawInstruments(TextRenderer& text, const CockpitInstruments& data);
    // Draws the cockpit over the finished picture: everything already drawn is outside the glass.
    void draw(const CockpitView& view);

private:
    GLuint program_ = 0, glassProgram_ = 0, towersProgram_ = 0, vao_ = 0, vbo_ = 0;
    GLsizei solidCount_ = 0, glassCount_ = 0;
    GLuint instrumentFbo_ = 0, instrumentTex_ = 0, dirtTex_ = 0, towersFbo_ = 0, towersTex_ = 0;
    double lastTime_ = -1, hyper_ = 0;     // 0..1, how much of the light is that of the tunnel
};

}  // namespace wx
