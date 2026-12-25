// The gate network and the settlements around the gates.
//
// A gate stands on at most one world per 64-light-year cell of a galaxy: the most hospitable landable
// planet of the cell's first star. Its address is that cell's coordinates, scrambled and written with seven
// symbols out of 36, so every valid address names exactly one cell and every gate has exactly one
// address. Worlds with air also carry a city around their gate.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "planet/civilization.h"
#include "planet/settlements.h"

namespace wx {

constexpr int kGateSymbols = 36;
constexpr int kGateLength = 7;

struct GateAddress {
    std::array<uint8_t, kGateLength> symbol{};
    bool operator==(const GateAddress& o) const { return symbol == o.symbol; }
};

// The key that types a symbol: 0-9 then A-Z.
char gateSymbolChar(int symbol);
int gateSymbolFromChar(char c);   // -1 when the character is not a symbol
std::string gateAddressText(const GateAddress& a);
// Readable grouped alphanumeric code (e.g. "K49-X2M-7").
std::string gateCodeFormatted(const GateAddress& a);

// Address of a level-1 cell; false when the cell is too far from the centre to have one.
bool encodeGateAddress(const CellKey& cell, GateAddress& out);
// Cell named by an address; false when the symbols do not form a valid address.
bool decodeGateAddress(const GateAddress& a, CellKey& out);

// A symbol's drawing: line segments between the points of a 3x3 grid (points 0..8, row by row).
struct GlyphStroke {
    uint8_t from, to;
};
std::vector<GlyphStroke> gateGlyph(int symbol);

// The gate world of a cell, if any.
struct GateWorld {
    StarId star;
    Star starData;
    int planet = 0;
};
bool gateWorldOfCell(const Galaxy& galaxy, const CellKey& cell, GateWorld& out);

// Layout of the site around a gate, in metres on the flattened ground: x east, z north, the gate at
// the origin facing south.
struct Building {
    float x, z, halfW, halfD, height;
    uint8_t style;
    uint32_t seed;
    // Turned about its centre: its own x axis (along halfW) points along (cos yaw, sin yaw) in the
    // site's (x, z), its own +z (its front, on a lane) along (-sin yaw, cos yaw). 0 in a city's grid.
    float yaw = 0;
    // A point of the site in the building's own frame, relative to its centre.
    void local(double px, double pz, double& u, double& v) const {
        const double c = std::cos(double(yaw)), s = std::sin(double(yaw)), dx = px - double(x), dz = pz - double(z);
        u = dx * c + dz * s;
        v = -dx * s + dz * c;
    }
    bool contains(double px, double pz, double margin) const {
        double u, v;
        local(px, pz, u, v);
        return std::fabs(u) < double(halfW) + margin && std::fabs(v) < double(halfD) + margin;
    }
};
// A stretch of lane of a village or of the old core of a town, in the site's metres.
struct Lane {
    float ax, az, bx, bz;
    float halfWidth;
};
// Someone in the city. A walker follows a long loop: along a segment keeping to its right, round its
// end in a half circle, back on the other side, and round again; some stop on the way to look at the
// gate. The others stand where they are, talking in small groups or watching the gate.
enum class WalkerKind : uint8_t { Walks, Talks, Watches };
struct Walker {
    float ax, az, bx, bz;    // the segment walked along; (ax, az) is where one who stands is
    float speed, phase;
    uint32_t seed;
    WalkerKind kind = WalkerKind::Walks;
    float facing = 0;        // heading of one who stands (radians from north towards east)
    float pauseAt = -1;      // distance along the loop where a walker stops for a while, or negative
    float pauseSeconds = 0;
};
// Where a walker is at a time and what it is doing.
struct WalkerState {
    float x = 0, z = 0;
    float heading = 0;       // radians from north towards east; it turns smoothly, never jumps
    double walked = 0;       // metres walked since time zero: drives the steps, so feet do not slide
    float moving = 1;        // 0 standing still .. 1 at full pace
    float curve = 0;         // radians turned per metre walked (positive towards the right)
};
constexpr double kCityRadiusM = 3600.0;   // of a metropolis of the last era, the largest of all
struct Site {
    bool city = false;
    // The city round a gate, with its plaza and its avenue; a settlement of the planet's land
    // (settlements.h) has neither, and its streets may be closer (`block`).
    bool gate = true;
    SettlementKind kind = SettlementKind::Metropolis;
    float block = 64.0f;          // metres between street centres
    CivilizationEra era = CivilizationEra::SciFi;
    SettlementState state = SettlementState::Metropolis;
    People people = People::Human;   // who built it (peoples.h): its buildings, its folk and its ships
    float cityRadius = float(kCityRadiusM);
    int population = 0;
    uint64_t seed = 0;
    float lobeA = 0, lobeB = 0;   // phases of the two waves that shape the city's outline
    std::vector<Building> buildings;
    std::vector<Walker> walkers;
    // The winding lanes of a village, or of a town's old core (none in a city laid out on a grid),
    // and the radius of that core.
    std::vector<Lane> lanes;
    float organicRadius = 0;
};
// Where the old core of a town gives way to its newer quarters, in the direction `angle` (radians): an
// uneven line round organicRadius, so that neither the houses nor the ground change along a circle.
// The site's ground shader repeats it.
double organicEdgeM(const Site& site, double angle);
// The phases of the two waves of the outline of the city with that seed (Site::lobeA and lobeB).
void cityLobes(uint64_t seed, double& lobeA, double& lobeB);
// Distance from a point to the middle of a lane, less its half width (negative on it).
double laneDistance(const Lane& lane, double x, double z);
// What makes a settlement other than the gate city: its kind, the radius of its built area and its
// seed (Settlement).
struct SiteShape {
    SettlementKind kind = SettlementKind::Village;
    float radiusM = 150.0f;
    uint64_t seed = 0;
    bool people = true;      // false: the buildings alone, for a settlement seen from afar
    // The bearings of the roads that leave it (Settlement::exits); none: two at random.
    std::vector<float> exits;
};
// The city round the gate of a planet, or with `shape` one of its other settlements.
Site generateSite(const Planet& planet, const CivilizationProfile* civ = nullptr, const SiteShape* shape = nullptr);
// The radius of a city of that era and state: the later the era, the larger by far.
double cityRadiusM(CivilizationEra era, SettlementState state);
WalkerState walkerState(const Walker& w, double time);
// The same, reduced to the place and the heading.
void walkerPosition(const Walker& w, double time, float& x, float& z, float& heading);
constexpr double kWalkerLaneM = 0.8;          // a walker keeps this far to the right of its segment

// What stands on the plaza and along the avenue of a city besides the gate: fountains, trees in their
// planters, flag poles, the two water channels that line the walk to the gate, raised planters with
// their benches, and lamp posts. The layout is the same in every city; people walk round these things.
enum class PlazaThingKind : uint8_t { Fountain, Tree, FlagPole, Channel, Planter, Bench, Lamp };
struct PlazaThing {
    PlazaThingKind kind;
    float x, z;
    float radius;            // of the ground a round thing takes, metres
    // A rectangular thing instead, when halfW > 0: its own x axis points along (cos yaw, sin yaw) in
    // the site's (x, z), and it rises to `height`.
    float halfW = 0, halfD = 0, yaw = 0, height = 0;
};
std::vector<PlazaThing> plazaThings();
// Whether a city has a formal plaza with these things: a gate city, not a village, and not in ruins.
bool hasFormalPlaza(const Site& site);
// How far a point is outside a thing's footprint, 0 inside it.
double plazaThingDistance(const PlazaThing& thing, double x, double z);

constexpr double kGateRadiusM = 4.4;          // radius of the middle of the ring
constexpr double kGateBoreM = 3.95;           // radius of the opening, which the open gate's surface fills
constexpr double kGateCentreHeightM = 5.25;   // of the ring's centre above the ground: the opening starts just above the platform
constexpr double kConsoleDistanceM = 16.0;    // the dialling console stands this far south of the gate
constexpr double kGatePlatformM = 1.2;        // height of the platform's top step, on which the ring stands
constexpr double kGateSettleSeconds = 3.2;    // after the surface forms, when it is at rest and can be crossed

// Portal architecture style on a site: Prismatic Arch everywhere by default, with Wormhole Relay
// (~50% of Sci-Fi metropolises, deterministically from site.seed) as an advanced futuristic variant.
enum class GateStyle : uint8_t { PrismaticArch, WormholeRelay };
inline GateStyle siteGateStyle(const Site& site) {
    if (site.era == CivilizationEra::SciFi && site.state == SettlementState::Metropolis &&
        ((site.seed ^ (site.seed >> 1) ^ (site.seed >> 7)) & 1ull)) {
        return GateStyle::WormholeRelay;
    }
    return GateStyle::PrismaticArch;
}

// Height of what one walks on at a point of the site, above the levelled ground: the three round
// steps of the gate's platform.
double gatePlatformHeightM(double x, double z);

// The ring carries a band of the 36 signs that turns, and nine lock housings that do not. Positions
// round the ring are counted in turns from the top, clockwise for someone who faces the gate from the
// south. The seven signs of an address lock in the three housings down each side, then the top one;
// the two at the bottom stay dark.
constexpr int kGateHousings = 9;
inline int gateLockHousing(int lock) {
    constexpr int housing[kGateLength] = {1, 2, 3, 6, 7, 8, 0};
    return housing[lock];
}
inline double gateLockTurn(int lock) { return double(gateLockHousing(lock)) / kGateHousings; }
// Where a sign sits on the band when the band is at rest.
inline double gateSignTurn(int symbol) { return (symbol + 0.5) / kGateSymbols; }
// How far the band must be turned, in 0..1, for a sign to stand under a lock.
double gateBandTurnFor(int symbol, int lock);
// The turn the band makes to get there from `from`: one way then the other like the dial of a safe
// (clockwise for even locks), unless that way is more than six tenths of a turn.
double gateBandTravel(double from, int symbol, int lock);
constexpr double kPlazaRadiusM = 96.0;

}  // namespace wx
