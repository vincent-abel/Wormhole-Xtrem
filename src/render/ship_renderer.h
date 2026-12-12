// The player's ship: a long-range courier built from code. A faceted hull with a wedge nose and a
// strake along its chines, a glazed canopy, swept wings with turned-down winglets, two armoured engine
// housings aft with their intakes, stabilisers and petalled nozzles, a smaller engine in the tail
// between them, landing gear and boarding stairs on the right side. It is shaded
// physically (painted plating with a livery, thermal tiles underneath, bare metal), its engines throw
// flames that are drawn as glowing gas, and it is drawn in front of the chase camera, round the
// cockpit or parked.
#pragma once
#include <epoxy/gl.h>

#include "core/math.h"

namespace wx {

// Size of the ship, for the code that places the camera and the pilot: metres from the origin.
constexpr double kShipHalfLength = 23.4, kShipHalfWidth = 9.7;
// The mouths of the two main engines, either side of the middle (metres, ship frame), and their radius:
// the exhaust starts there. The tail engine's mouth is between them, on the middle.
constexpr double kMainNozzleX = 2.60, kMainNozzleY = 1.35, kMainNozzleZ = 19.0, kMainNozzleR = 1.02;
// Where the pilot's eyes are at rest, in the ship's frame (metres: x right, y up, bow towards -z): under
// the glazed canopy on the hull's back, 8.2 m behind the nose and 2.3 m above it. The canopy's panes and
// struts are those of the room drawn by render/cockpit_renderer.cpp, which is built round this point.
constexpr double kCockpitEyeX = 0.0, kCockpitEyeY = 3.30, kCockpitEyeZ = -15.2;

// The frame of the canopy, in metres from the eyes (x right, y up, bow towards -z): the feet (on the
// sill) and the heads (under the roof) of its three pillars on either side (s = -1 left, 1 right).
// The cockpit's room builds its struts and panes on them, and the hull's glass paints its frames where
// they are seen from the eyes. The windscreen leans back 45 degrees from a sill low enough for the nose
// to show over it; headA is placed so that the quarter pane between the first two pillars is flat.
namespace canopy {
constexpr double kSillY = -0.42, kTopY = 0.64, kWallX = 1.30, kHeadBX = 0.668;
constexpr double kScreenFootX = 0.95, kScreenFootY = -0.89, kScreenFootZ = -2.75;   // the foot of the windscreen
constexpr double kScreenHeadX = 0.417, kScreenHeadZ = -1.25;                          // and its head
constexpr double kPillarBZ0 = -0.55, kPillarBZ1 = -0.40, kPillarCZ = 0.55;
inline dvec3 footA(double s) { return {s * kScreenFootX, kScreenFootY, kScreenFootZ}; }
inline dvec3 headA(double s) { return {s * kScreenHeadX, kTopY, kScreenHeadZ}; }
inline dvec3 footB(double s) { return {s * kWallX, kSillY, kPillarBZ0}; }
inline dvec3 headB(double s) { return {s * kHeadBX, kTopY, kPillarBZ1}; }
inline dvec3 footC(double s) { return {s * kWallX, kSillY, kPillarCZ}; }
inline dvec3 headC(double s) { return {s * kHeadBX, kTopY, kPillarCZ}; }
// Height of the sill at z: down along the windscreen's foot, up along the quarter pane's, level beside the pilot.
inline double sillAt(double z) {
    const double t = (z - kScreenFootZ) / (kPillarBZ0 - kScreenFootZ);
    return t <= 0 ? kScreenFootY : t >= 1 ? kSillY : kScreenFootY + (kSillY - kScreenFootY) * t;
}
}  // namespace canopy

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
    ShipRenderer();
    ~ShipRenderer();
    ShipRenderer(const ShipRenderer&) = delete;
    ShipRenderer& operator=(const ShipRenderer&) = delete;

    // Draws into the bound framebuffer, which holds the scene's depth, so mountains can hide the ship:
    // the HDR picture, or the finished one with `overPicture`. While the sun's shadow maps are being drawn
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
    GLsizei canopyCount_ = 0;          // the last vertices of the full mesh: the canopy's glass and struts
};

}  // namespace wx
