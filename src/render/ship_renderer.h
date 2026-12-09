// The player's ship: a survey corvette built from code (hull, bridge, tanks, three engines, landing
// legs), drawn in front of the chase camera or parked on the ground.
#pragma once
#include <epoxy/gl.h>

#include "core/math.h"

namespace wx {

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
    dvec3 velDir{0, 0, -1};   // direction of travel, for that glow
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
    GLsizei vertexCount_ = 0, plumeStart_ = 0;
};

}  // namespace wx
