// The lamps that stand by the water at night, whose light the terrain shader mirrors in the rivers, the
// lakes and the sea as streaks broken by the ripples (PlanetRenderer::setWaterLights).
#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/math.h"
#include "planet/civilization.h"

namespace wx {

class Terrain;
struct SettlementView;

constexpr int kMaxWaterLights = 32;
constexpr int kMaxWaterDecks = 64;    // room for the pieces of two arches

struct WaterLight {
    dvec3 relKm;               // the lamp, relative to the camera, in the frame of the system
    dvec3 toKm;                // the other end of a line of light (a strip along a deck); relKm for a lamp
    float rgb[3] = {0, 0, 0};  // the light of its reflection where the water mirrors it whole
    // The pieces of the bridge near it (WaterLights::decks, `decks` of them from `deck`) that hide it
    // from the water they stand over; -1 for none.
    int deck = -1, decks = 0;
};

// A piece of a bridge, which hides the lamps beyond it from the water under it: a flat rectangle (the
// deck over the river, a stretch of a ramp, a stretch of a rib of an arch), its middle relative to the
// camera and half of each side as a vector, all in the frame of the system (km).
struct WaterDeck {
    dvec3 centreKm, halfAlong, halfAcross;
};

// The pieces of one bridge, decks[first] to decks[first + count - 1], and how far round its middle
// a lamp is near enough to it to be hidden by them.
struct WaterBridge {
    dvec3 centreKm;
    double reachKm = 0;
    int first = 0, count = 0;
};

struct WaterLights {
    std::vector<WaterLight> lights;
    std::vector<WaterDeck> decks;
    std::vector<WaterBridge> bridges;
};

// Gives each lamp that is not on a bridge the pieces of the nearest bridge it is near enough to.
void hideBehindBridges(WaterLights& lights);

// How far the nearest of its light is from the camera.
double waterLightDistanceKm(const WaterLight& light);
// Keeps the nearest kMaxWaterLights of `lights`, nearest first.
void keepNearestWaterLights(std::vector<WaterLight>& lights);

// The lamps of the settlements that look down on water within a kilometre and a half: a few at the edge
// of each such place, on its side towards the water, found once for each (a few hundred readings of the
// terrain) and kept until another planet is given.
class ShoreLights {
public:
    void collect(const SettlementView& view, const Terrain& terrain, CivilizationEra era, SettlementState state, std::vector<WaterLight>& out);

private:
    const Terrain* terrain_ = nullptr;
    std::unordered_map<int, std::vector<dvec3>> spots_;   // directions from the planet's centre, in its own frame
};

// Dims each lamp by how much of it the ground hides from the water that mirrors it to the eye: a hill
// or a high bank between the stretch of water where its streak lies and the lamp. Each lamp is read
// again only once the camera has moved enough for it to change, a few each frame.
class WaterLightTerrainShade {
public:
    void apply(const SettlementView& view, const Terrain& terrain, std::vector<WaterLight>& lights);

private:
    struct Seen {
        dvec3 eye;            // where the camera was, in the planet's own frame (km)
        double shown = 1.0;
        uint64_t frame = 0;
    };
    double reckon(const dvec3& eye, const dvec3& lamp, const Terrain& terrain, double radiusKm) const;
    const Terrain* terrain_ = nullptr;
    std::unordered_map<uint64_t, Seen> seen_;   // by the lamp's place, to the metre
    uint64_t frame_ = 0;
};

}  // namespace wx
