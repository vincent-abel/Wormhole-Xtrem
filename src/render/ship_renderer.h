// The player's ship: a long-range courier built from code. A lifting body with a rounded nose, a
// glazed canopy, delta wings blended into the hull, an engine nacelle through each wing, two canted
// fins, two large engine bells aft, landing gear and boarding stairs on the right side. It is shaded
// physically (painted plating with a livery, thermal tiles underneath, bare metal), its engines throw
// flames that are drawn as glowing gas, and it is drawn in front of the chase camera or parked.
#pragma once
#include <epoxy/gl.h>

#include "core/math.h"

namespace wx {

// Size of the ship, for the code that places the camera and the pilot: metres from the origin.
constexpr double kShipHalfLength = 23.4, kShipHalfWidth = 9.5, kShipTop = 8.0;
// Where the pilot's eyes are under the canopy, in the ship's frame (metres: x right, y up, bow
// towards -z). The canopy is a glazed blister on the hull's back from z = -18.8 to z = -10.6, at most
// 2.76 m wide and highest (y = 3.4) at z = -16.0; its glazing ends at z = -14.1, the rest is a solid
// fairing. The hull's nose is 7.5 m ahead of the eyes and 2 m below them.
constexpr double kShipEyeX = 0.0, kShipEyeY = 3.0, kShipEyeZ = -15.9;

struct ShipView {
    dvec3 positionKm;     // ship's centre relative to the camera
    Basis ship;           // the ship's attitude
    Mat4 viewProj;
    dvec3 sunDir;         // towards the main light
    float sunColor[3];
    double thrust;        // 0..1, push of the engines
    bool hyperspace;      // engines burn blue-white
    double gear;          // 0 = landing gear folded, 1 = down
    double ramp = 0;      // 0 = boarding stairs folded into the hull, 1 = down
    double time = 0;      // seconds, for the lights, the sensor and the flames
    double heat = 0;      // 0..1, glow of the hull rubbing against the air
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
};

class ShipRenderer {
public:
    ShipRenderer();
    ~ShipRenderer();
    ShipRenderer(const ShipRenderer&) = delete;
    ShipRenderer& operator=(const ShipRenderer&) = delete;

    // Draws into the bound framebuffer, which already holds the finished (tone-mapped) picture and
    // the scene's depth, so mountains can hide the ship. While the sun's shadow maps are being drawn
    // (sunShadowState().drawing), only the hull's depth is drawn, from a lighter mesh.
    void draw(const ShipView& view);

private:
    void drawFlames(const ShipView& view, const float* shipAxes, double burn);
    void drawLamps(const ShipView& view, const float* shipAxes, double burn);

    GLuint program_ = 0, depthProgram_ = 0, flameProgram_ = 0, lampProgram_ = 0;
    GLuint vao_ = 0, vbo_ = 0, lampVao_ = 0, lampVbo_ = 0, emptyVao_ = 0;
    GLuint noise_ = 0, marks_ = 0;
    GLint first_[2] = {0, 0};          // the mesh in full, then a lighter one for a ship seen from far
    GLsizei count_[2] = {0, 0}, lampCount_ = 0;
};

}  // namespace wx
