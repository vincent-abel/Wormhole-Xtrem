// The gate network and the settlements around the gates.
//
// A gate stands on at most one world per 64-light-year cell of a galaxy: the most hospitable landable
// planet of the cell's first star. Its address is that cell's coordinates, scrambled and written with seven
// symbols out of 36, so every valid address names exactly one cell and every gate has exactly one
// address. Worlds with air also carry a city around their gate.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "galaxy/galaxy.h"
#include "galaxy/system.h"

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
};
struct Walker {
    float ax, az, bx, bz;    // walks back and forth between these two points
    float speed, phase;
    uint32_t seed;
};
struct Site {
    bool city = false;
    int population = 0;
    uint64_t seed = 0;
    float lobeA = 0, lobeB = 0;   // phases of the two waves that shape the city's outline
    std::vector<Building> buildings;
    std::vector<Walker> walkers;
};
Site generateSite(const Planet& planet);
// Where a walker is at a time, and which way it faces (radians from north towards east).
void walkerPosition(const Walker& w, double time, float& x, float& z, float& heading);

constexpr double kGateRadiusM = 4.4;          // radius of the ring
constexpr double kGateCentreHeightM = 5.9;    // of the ring's centre above the ground
constexpr double kConsoleDistanceM = 16.0;    // the dialling console stands this far south of the gate
constexpr double kPlazaRadiusM = 96.0;
constexpr double kCityRadiusM = 1100.0;

}  // namespace wx
