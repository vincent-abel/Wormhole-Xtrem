// The bridges that carry the roads between two settlements over a river: where one can stand, and its
// shape, which the renderer, the walker and the ship all go by. The place and the size of a bridge do not
// depend on the era of its people; what it is built of does (see render/bridge_renderer.h).
#pragma once
#include <cstdint>
#include <functional>

#include "core/math.h"

namespace wx {

struct Bridge {
    dvec3 a, b;                // unit vectors: the middle of the road where the deck leaves the ground, on each side
    double waterKm = 0;        // level of the river
    double groundA = 0, groundB = 0;   // metres above the water: the ground at each end
    double deck = 5;           // and the deck, over the water
    double bankA = 0, bankB = 0;       // metres along it from `a` to the edge of the water on each side
    double length = 0;         // metres from `a` to `b`
    double halfWidth = 3;      // metres
    uint32_t seed = 0;

    // Height of the deck over the water (metres), `along` metres from `a`: it climbs from the ground, is level
    // over the river, and goes down again.
    double deckAt(double along) const {
        if (along < bankA) return lerp(groundA, deck, smoothstep(0.0, bankA, along));
        if (along > bankB) return lerp(groundB, deck, smoothstep(length, bankB, along));
        return deck;
    }
    // The frame it is laid out in: its middle at the level of the water, x from `a` to `b`, y up, z across.
    struct Frame {
        dvec3 origin, x, y, z;     // the origin in km from the planet's centre, in its own frame
        dvec3 local(const dvec3& km) const {
            const dvec3 d = (km - origin) * 1000.0;
            return {dot(d, x), dot(d, y), dot(d, z)};
        }
    };
    Frame frame(double radiusKm) const;
};

// A river near a point: how far its middle is (km, about), which side of it the point is on by the sign, and
// half its width there. `lakeKm`: how much of that is a lake.
struct RiverSpot {
    bool near = false;
    double sideKm = 0, halfKm = 0, lakeKm = 0, levelKm = 0;
};
using RiverAt = std::function<RiverSpot(const dvec3& dir)>;
// Height of the ground at its finest, and the level of the water there (both km).
using GroundAndWater = std::function<double(const dvec3& dir, double& waterKm)>;

constexpr double kLongestBridgeM = 360.0;      // of water
constexpr double kBridgeRampM = 42.0;          // on each bank

// The place for a bridge on the way from one point to another, when a single river runs between them: the
// narrowest one within `asideKm` of the straight line, square to the river, with low banks. False when there
// is none.
bool findBridge(const dvec3& from, const dvec3& to, double radiusKm, double asideKm, const RiverAt& river, const GroundAndWater& ground, double halfWidthM, Bridge& out);

}  // namespace wx
