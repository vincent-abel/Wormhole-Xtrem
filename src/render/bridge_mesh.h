// What a bridge is built of, by the era of its people: a trestle of logs, arches of stone, a truss of
// steel on piers, or a white deck hung from a slender arch.
#pragma once
#include <cstdint>
#include <vector>

#include "planet/bridges.h"
#include "planet/civilization.h"
#include "planet/collision.h"

namespace wx {

enum class BridgeMaterial : uint8_t { Log = 0, Planks, Stone, Cobbles, Steel, Concrete, Asphalt, Shell, Glow };

struct BridgeVertex {
    float x, y, z;         // metres in Bridge::frame
    float nx, ny, nz;
    float material;        // BridgeMaterial
    float tone;            // 0..1, differs from a piece to the next
};

// Its lamps at night: torches, lanterns or street lamps on both sides, `count` of them at even steps from one
// end to the other; or, of the newest, a line of light along each edge (count 0).
struct BridgeLamps {
    int count = 0;
    double sideM = 0, highM = 0;       // from the middle of the deck, and above it
};
BridgeLamps bridgeLamps(const Bridge& b, CivilizationEra era);

// The triangles of the bridge.
std::vector<BridgeVertex> buildBridge(const Bridge& b, CivilizationEra era, bool ruins);

// The middle line of a rib of the arch of a newer bridge (CivilizationEra::SciFi), `t` from 0 at one foot to
// 1 at the other, on the side `side` (-1 or 1), in the frame of the bridge (x from its middle).
dvec3 bridgeArchAt(const Bridge& b, double t, double side);

// What of it stops the ship: the deck, its sides and, of a newer one, the arch, as boxes whose x and z are
// those of the frame.
std::vector<SolidBox> bridgeSolids(const Bridge& b, CivilizationEra era);

}  // namespace wx
