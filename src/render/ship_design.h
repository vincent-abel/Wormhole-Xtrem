// The player's ship comes in three designs, which the player chooses between in the menu: the modern
// courier, one smooth hull with its engine nacelles blended into it, the classic one, a lifting body with an engine nacelle through
// each wing, and the runic one, a broad hammer of a head carried on a slender neck before a long sculpted body. This is what the rest of the game needs to know of them: their names, the measures that
// differ from one to the other (among them the bubble canopies of the modern and the runic one), and those they share (the
// length, the pilot's seat, the sill of the canopy and the classic one's framed canopy, round which the
// cockpit is built). The meshes are in render/ship_modern.cpp,
// render/ship_classic.cpp and render/ship_runic.cpp. No graphics here, so that the settings and the tests can use it.
#pragma once
#include <iterator>
#include <string>

#include "core/math.h"

namespace wx {

enum class ShipDesign { Modern, Classic, Runic };
constexpr int kShipDesignCount = 3;

// The name of a design in the settings file and on the command line, and in the menu.
inline const char* shipDesignId(ShipDesign d) { return d == ShipDesign::Classic ? "classic" : d == ShipDesign::Runic ? "runic" : "modern"; }
inline const char* shipDesignLabel(ShipDesign d) { return d == ShipDesign::Classic ? "Classic" : d == ShipDesign::Runic ? "Runic" : "Modern"; }
// Reads a design's id; false (and `design` untouched) when it names none.
inline bool parseShipDesign(const std::string& id, ShipDesign& design) {
    for (int i = 0; i < kShipDesignCount; ++i)
        if (id == shipDesignId(ShipDesign(i))) {
            design = ShipDesign(i);
            return true;
        }
    return false;
}

// The mouth of an engine, where its exhaust starts: metres in the ship's frame (x right, y up, bow
// towards -z), and its radius.
struct ShipEngine {
    double x, y, z, r;
};
constexpr int kMaxShipEngines = 4;

// The glass of a bubble canopy, in sections from the pilot's eyes (metres: x right, y up, bow towards
// -z): {z, half width at the sill, height of the top, half width of the top, rounding of its upper
// corners}. The foot of the glass is just under the room's sill (canopy::sillAt below).
struct CanopySection {
    double z, halfWidth, top, halfTop, rounding;
};
// The modern design's: one sweep of glass from the nose to behind the pilot's head, held by a slim
// bow round the windscreen, a hoop over the shoulders and one at its end (shipmesh::canopyMembers).
inline constexpr CanopySection kModernCanopy[] = {{-2.85, 1.00, -0.86, 0.94, 0.0}, {-2.55, 1.07, -0.58, 0.84, 0.18}, {-2.10, 1.17, -0.12, 0.74, 0.30},
                                                  {-1.60, 1.26, 0.40, 0.68, 0.36}, {-1.10, 1.33, 0.74, 0.68, 0.40}, {-0.40, 1.36, 0.80, 0.72, 0.42},
                                                  {0.62, 1.36, 0.78, 0.72, 0.42}};
// The runic design's: a drop of glass, rounder in section, that rises out of the crest of the head.
inline constexpr CanopySection kRunicCanopy[] = {{-2.85, 1.00, -0.86, 0.92, 0.0}, {-2.55, 1.08, -0.60, 0.80, 0.20}, {-2.10, 1.19, -0.17, 0.66, 0.36},
                                                 {-1.60, 1.28, 0.31, 0.56, 0.46}, {-1.10, 1.34, 0.64, 0.52, 0.54}, {-0.40, 1.37, 0.78, 0.52, 0.58},
                                                 {0.62, 1.37, 0.74, 0.50, 0.58}};

// What differs from one design to the other, for the code that places the walker, the exhaust and
// the flames, and for the cockpit.
struct ShipMeasures {
    double halfWidth;                         // metres from the axis to the wing tips
    ShipEngine engines[kMaxShipEngines];      // the two main engines first, left then right
    int engineCount;
    double doorZ;                             // the middle of the door, on the right flank, along the ship
    // A bubble canopy's glass (kModernCanopy), or none: the framed canopy of canopy:: below, with
    // three pillars on either side.
    const CanopySection* bubble;
    int bubbleCount;
    // Engines that push with a calm stream of blue light rather than a burning jet with its shocks.
    bool calmDrives = false;
};

// Two main engines in nacelles either side of the middle, and a smaller one in the tail between them.
constexpr ShipMeasures kModernShip{9.7, {{-2.60, 1.35, 19.0, 1.02}, {2.60, 1.35, 19.0, 1.02}, {0.0, 1.35, 19.0, 0.62}}, 3, -11.0, kModernCanopy, int(std::size(kModernCanopy))};
// Two large engine bells aft, and one in each wing's nacelle.
constexpr ShipMeasures kClassicShip{9.5, {{-2.20, 1.35, 19.0, 1.18}, {2.20, 1.35, 19.0, 1.18}, {-5.55, 1.30, 15.3, 0.82}, {5.55, 1.30, 15.3, 0.82}}, 4, -0.7, nullptr, 0};
// Two ring drives low in the haunches, and a smaller one above and between them.
constexpr ShipMeasures kRunicShip{9.5, {{-2.35, 1.45, 20.7, 1.12}, {2.35, 1.45, 20.7, 1.12}, {0.0, 3.55, 20.2, 0.62}}, 3, 1.6, kRunicCanopy, int(std::size(kRunicCanopy)), true};
constexpr const ShipMeasures& shipMeasures(ShipDesign d) { return d == ShipDesign::Classic ? kClassicShip : d == ShipDesign::Runic ? kRunicShip : kModernShip; }

// The runic hull as balls, for its meetings with buildings and bridges (Game::collideShip): {x, y, z,
// radius} in metres. They wrap the whole skin, the head's arms and leading edge, the neck, the body and
// the crest up to its stern post, within a few tenths of a metre; none reaches below the landing feet,
// and those under the head and the body come down to them.
constexpr double kRunicHullBalls[][4] = {
    {-0.6, 0.95, -22.2, 1.2}, {0.6, 0.95, -22.2, 1.2}, {-4.2, 0.85, -21.3, 1.6}, {4.2, 0.85, -21.3, 1.6}, {-1.8, 0.75, -20.9, 2.0},
    {1.8, 0.75, -20.9, 2.0}, {-4.2, 0.55, -19.4, 2.3}, {4.2, 0.55, -19.4, 2.3}, {-6.6, 0.75, -19.1, 2.0}, {6.6, 0.75, -19.1, 2.0},
    {-0.6, 0.55, -18.8, 2.3}, {0.6, 0.55, -18.8, 2.3}, {-7.2, 0.55, -17.6, 2.3}, {7.2, 0.55, -17.6, 2.3}, {-2.4, 1.15, -15.2, 2.9},
    {2.4, 1.15, -15.2, 2.9}, {-7.2, 0.55, -15.2, 2.3}, {7.2, 0.55, -15.2, 2.3}, {0.0, 2.85, -13.5, 1.6}, {-7.2, 0.55, -13.4, 2.3},
    {7.2, 0.55, -13.4, 2.3}, {-1.2, 1.15, -10.4, 2.9}, {1.2, 1.15, -10.4, 2.9}, {0.0, 1.85, -6.3, 1.6}, {0.0, 1.45, -2.3, 3.2},
    {-0.6, 1.85, 0.1, 2.6}, {0.6, 1.85, 0.1, 2.6}, {-0.6, 1.85, 3.5, 3.6}, {0.6, 1.85, 3.5, 3.6}, {-1.2, 2.45, 6.7, 3.2},
    {1.2, 2.45, 6.7, 3.2}, {-0.6, 1.85, 9.5, 3.6}, {0.6, 1.85, 9.5, 3.6}, {0.0, 3.35, 12.7, 2.6}, {-1.8, 1.65, 13.0, 2.9},
    {1.8, 1.65, 13.0, 2.9}, {-0.6, 2.25, 17.1, 4.0}, {0.6, 2.25, 17.1, 4.0}, {-0.6, 2.25, 18.3, 4.0}, {0.6, 2.25, 18.3, 4.0},
    {0.0, 5.45, 20.9, 1.2}
};

// Where the landing feet of each design stand, metres in the ship's frame: x right, z aft (the bow
// towards -z); their soles are at shipmesh::kGroundY. Those of the meshes: a nose leg and one under
// each nacelle for the modern and the classic ship, two pylons under the head's arms and two under
// the body for the runic one.
struct ShipFoot {
    double x, z;
};
inline constexpr ShipFoot kModernFeet[] = {{0.0, -14.2}, {-2.60, 9.5}, {2.60, 9.5}};
inline constexpr ShipFoot kClassicFeet[] = {{0.0, -14.2}, {-5.55, 9.0}, {5.55, 9.0}};
inline constexpr ShipFoot kRunicFeet[] = {{-5.1, -17.2}, {5.1, -17.2}, {-2.1, 9.6}, {2.1, 9.6}};
struct ShipFeet {
    const ShipFoot* foot;
    int count;
};
constexpr ShipFeet shipFeet(ShipDesign d) {
    return d == ShipDesign::Classic ? ShipFeet{kClassicFeet, int(std::size(kClassicFeet))}
           : d == ShipDesign::Runic ? ShipFeet{kRunicFeet, int(std::size(kRunicFeet))}
                                    : ShipFeet{kModernFeet, int(std::size(kModernFeet))};
}

// ---- What the designs share ----

// Half the ship's length, for the code that places the camera and the pilot: metres from the origin.
constexpr double kShipHalfLength = 23.4;
// Where the pilot's eyes are at rest, in the ship's frame (metres: x right, y up, bow towards -z): under
// the glazed canopy on the hull's back, 8.2 m behind the nose and 2.3 m above it. The canopy's panes and
// struts are those of the room drawn by render/cockpit_renderer.cpp, which is built round this point.
constexpr double kCockpitEyeX = 0.0, kCockpitEyeY = 3.30, kCockpitEyeZ = -15.2;

// The frame of the classic design's canopy, in metres from the eyes (x right, y up, bow towards -z): the
// feet (on the sill) and the heads (under the roof) of its three pillars on either side (s = -1 left,
// 1 right); its sill is every design's. The cockpit's room builds its struts and panes on them, and the hull's glass paints its frames where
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

}  // namespace wx
