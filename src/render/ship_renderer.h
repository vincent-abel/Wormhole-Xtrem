// The player's ship: a patrol cruiser built from code (hull, deckhouse, hangar pods, bridge tower with
// the pilot's cockpit, engine block, turrets, landing legs), shaded physically with generated plating
// textures, drawn in front of the chase camera, round the cockpit or parked on the ground.
#pragma once
#include <epoxy/gl.h>

#include "core/math.h"

namespace wx {

// Size of the ship, for the code that places the camera and the pilot: metres from the origin.
constexpr double kShipHalfLength = 23.4, kShipHalfWidth = 9.5, kShipTop = 8.0;
// Where the pilot's eyes are at rest, in the ship's frame (metres: x right, y up, bow towards -z): in
// the glazed cockpit at the front of the bridge tower, from where the deck and the bow are in sight.
constexpr double kCockpitEyeX = 0.0, kCockpitEyeY = 4.9, kCockpitEyeZ = 4.2;

struct ShipView {
    dvec3 positionKm;     // ship's centre relative to the camera
    Basis ship;           // the ship's attitude
    Mat4 viewProj;
    dvec3 sunDir;         // towards the main light
    float sunColor[3];
    double thrust;        // 0..1, brightness of the engines
    bool hyperspace;      // engines burn blue-white
    double gear;          // 0 = landing gear folded, 1 = down
    double ramp = 0;      // 0 = boarding ramp closed, 1 = down
    double time = 0;      // seconds, for the lights, the dish and the flames
    double heat = 0;      // 0..1, glow of the hull rubbing against the air
    bool cockpitOpen = false;   // seen from the pilot's seat: the cockpit is left out (CockpitRenderer draws its inside)
    dvec3 velDir{0, 0, -1};   // direction of travel, for that glow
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
    // the scene's depth, so mountains can hide the ship.
    void draw(const ShipView& view);

private:
    GLuint program_ = 0, vao_ = 0, vbo_ = 0;
    GLsizei vertexCount_ = 0, cockpitStart_ = 0, plumeStart_ = 0;
};

}  // namespace wx
