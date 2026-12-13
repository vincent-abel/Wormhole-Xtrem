// The room round the pilot's eyes, as a mesh: the canopy's frame and glass, the dashboard under its
// glare shield with three displays in their housings, the banks of keys and switches, the side consoles
// with the throttle and the stick, the seat, the floor and the door behind. It is built round the
// design's canopy (render/ship_design.h): the framed one of the classic ship, or the modern ship's
// bubble with its slim bow and hoops; the runic ship has a room of its own (render/cockpit_runic.cpp). Drawn by render/cockpit_renderer.cpp. The keys' legends and the
// screens' pictures come from one texture, the atlas, laid out here. No graphics here.
#pragma once
#include <array>
#include <cstddef>
#include <vector>

#include "core/math.h"
#include "render/ship_design.h"

namespace wx::cockpit {

// What a vertex is made of; the shader treats each differently. A moving part adds kLeverMotion (the
// throttle) or kStickMotion (the stick) to its material.
constexpr float kPaintPart = 0.0f, kPaddedPart = 1.0f, kBrushedPart = 2.0f, kScreenPart = 3.0f, kKeyPart = 4.0f, kSeatPart = 5.0f,
                kGlassPart = 6.0f, kLampPart = 7.0f, kFloorPart = 8.0f, kCompositePart = 9.0f, kStripePart = 10.0f, kRubberPart = 11.0f,
                kPrintPart = 12.0f, kAlloyPart = 13.0f, kBraidPart = 14.0f, kRunePart = 15.0f;
// The places on the runic console's skin start at this u; signs cut in the alloy rather than lit in a
// stone count theirs from kEngravedU.
constexpr float kSkinU = 20.0f, kEngravedU = 600.0f;
constexpr float kLeverMotion = 16.0f, kStickMotion = 32.0f;
// What a lamp is (the u of its vertices): a lamp of the cabin under the roof, a strip of accent
// light, or a lamp that shows its own colour.
constexpr float kCabinLamp = 0.0f, kAccentLamp = 1.0f, kStatusLamp = 2.0f;

struct Vertex {
    float px, py, pz;
    float nx, ny, nz;
    float r, g, b;        // tint of the material; for glass, r and g are its own metres across the pane
    float part;
    float u, v;           // screens and keys: place in the atlas; padded parts: metres along and from the nearest seam;
                          // alloy: metres along and round the console, from kSkinU on; braids and signs: along their band, and across it from -1 to 1
    float open;           // 1 in the open room .. 0 in a recess no light reaches
};

// The room, in metres from the pilot's eyes at rest: x right, y up, the bow towards -z.
constexpr double kFloorY = -1.15, kSillY = canopy::kSillY, kTopY = canopy::kTopY, kBackZ = 1.05, kWallX = canopy::kWallX, kConsoleY = -0.45;
// Where the throttle and the stick are hinged (the vertex shader turns them about these points).
constexpr double kLeverX = -0.95, kLeverY = -0.47, kLeverZ = 0.00, kStickX = 0.95, kStickY = -0.45, kStickZ = -0.02;

// The atlas the screens are drawn into each frame, with the keys' legends under them (pixels, from the top left).
constexpr int kAtlasW = 1024, kAtlasH = 1024;
struct Rect {
    float x, y, w, h;
};
// The wide display in the middle (speed, attitude, range), and the two either side: the flight on the
// left (throttle, power, pitch and roll), the navigation on the right (target, drive, lamps).
constexpr Rect kMainRect{0, 0, 1024, 284}, kFlightRect{0, 292, 508, 320}, kNavRect{516, 292, 508, 320};
// The legends: cells of a grid, one per kind of key.
constexpr float kLegendTop = 620, kLegendW = 128, kLegendH = 39;
constexpr int kLegendColumns = 8;
inline Rect legendCell(int i) { return {float(i % kLegendColumns) * kLegendW, kLegendTop + float(i / kLegendColumns) * kLegendH, kLegendW, kLegendH}; }
// How a legend is lit: its colour, and whether its lamp is on by itself (the renderer lights the
// others from the flight's state).
enum class Glow { White, Cyan, Amber, Green, Red };
struct Legend {
    const char* text;
    Glow glow;
    bool lit;
};
// The legends live in the order of the table; the first ones are lit from the flight.
enum LiveLegend { kGearKey, kLandKey, kHyperKey, kWarnKey, kTargetKey, kThrustKey, kLiveLegends };
constexpr Legend kLegends[] = {
    {"GEAR", Glow::Green, false}, {"LAND", Glow::Green, false}, {"HYPR", Glow::Amber, false}, {"WARN", Glow::Red, false},
    {"TGT", Glow::Amber, false},  {"THR", Glow::Cyan, false},   {"FLT", Glow::Cyan, true},    {"ENG", Glow::White, false},
    {"PWR", Glow::White, false},  {"SYS", Glow::White, false},  {"CFG", Glow::White, false},  {"NAV", Glow::Cyan, true},
    {"MAP", Glow::White, false},  {"JMP", Glow::White, false},  {"COM", Glow::White, false},  {"SCAN", Glow::Cyan, true},
    {"DOCK", Glow::White, false}, {"LGT", Glow::Green, true},   {"AUX", Glow::White, false},  {"ECM", Glow::White, false},
    {"SHLD", Glow::Green, true},  {"FUEL", Glow::White, false}, {"CAM", Glow::White, false},  {"AP", Glow::Cyan, false},
    {"ALT", Glow::White, false},  {"HDG", Glow::White, false},  {"SPD", Glow::White, false},  {"MODE", Glow::White, false},
    {"ENT", Glow::Cyan, false},   {"CLR", Glow::Amber, false},  {"RCS", Glow::Green, true},   {"IFF", Glow::White, false},
    {"EXT", Glow::White, false},  {"INT", Glow::White, false},  {"DIM", Glow::White, false},  {"TEST", Glow::Amber, false},
    {"RST", Glow::White, false},  {"MSTR", Glow::Amber, true},  {"ARM", Glow::Red, false},    {"SAFE", Glow::Green, true},
    {"CAB", Glow::White, true},   {"O2", Glow::Green, true},    {"HEAT", Glow::White, false}, {"FAN", Glow::White, true},
    {"DEFG", Glow::White, false}, {"BRK", Glow::Amber, false},  {"PG", Glow::White, false},   {"SEL", Glow::White, false},
};
constexpr int kLegendCount = int(sizeof(kLegends) / sizeof(kLegends[0]));
// The legends that are printed, not lit: the placards of the panels.
constexpr const char* kPlacards[] = {"FLIGHT", "NAVIGATION", "SYSTEMS", "ENGINE", "LIGHTS", "ENVIRON", "DRIVE", "MASTER ARM", "POWER", "COMMS", "RADAR", "EMERGENCY"};
constexpr int kPlacardCount = int(sizeof(kPlacards) / sizeof(kPlacards[0]));
inline Rect placardCell(int i) { return {float(i % 4) * 256.0f, kLegendTop + 6.0f * kLegendH + 4.0f + float(i / 4) * 24.0f, 256.0f, 24.0f}; }
static_assert(kLegendCount <= 6 * kLegendColumns && kPlacardCount <= 12, "the legends and the placards share the bottom of the atlas");
// The small displays of the side consoles, under the placards: the power's distribution and the
// systems on the left, the radios and a radar scope on the right.
enum SmallDisplay { kPowerDisplay, kSystemsDisplay, kCommsDisplay, kRadarDisplay, kSmallDisplays };
inline Rect smallDisplayRect(int i) { return {float(i) * 256.0f + 2.0f, kLegendTop + 6.0f * kLegendH + 4.0f + 3.0f * 24.0f + 4.0f, 252.0f, 88.0f}; }
static_assert(kLegendTop + 6 * kLegendH + 4 + 3 * 24 + 4 + 88 <= kAtlasH, "the small displays fit at the foot of the atlas");

// The panes of glass of the framed canopy: the windscreen, a quarter pane and a side window on either
// side, two in the roof.
using Pane = std::array<dvec3, 4>;
std::vector<Pane> canopyPanes();
constexpr int kPaneCount = 7;

// Lamps that light the room: where they are, and the colour they send at full strength.
struct RoomLight {
    dvec3 at;
    float r, g, b;
};

struct Mesh {
    std::vector<Vertex> verts;       // what is solid, then the glass from `glassStart` on
    size_t glassStart = 0;
    std::array<dvec3, 3> screens;    // the middle of each display, a little in front of it: main, flight, navigation
    std::vector<RoomLight> accents;  // the strips of accent light and the small displays, as a few lamps
    // The members of a bubble canopy's frame, for their shadows: pieces from one point to the next,
    // each first point with the member's half width. Empty for the framed canopy.
    std::vector<std::array<float, 4>> struts;
};
// The room of a design.
Mesh buildMesh(ShipDesign design);

}  // namespace wx::cockpit
