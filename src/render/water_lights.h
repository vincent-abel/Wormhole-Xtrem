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

struct WaterLight {
    dvec3 relKm;               // the lamp, relative to the camera, in the frame of the system
    float rgb[3] = {0, 0, 0};  // the light of its reflection where the water mirrors it whole
};

// Keeps the nearest kMaxWaterLights of `lights`, nearest first.
void keepNearestWaterLights(std::vector<WaterLight>& lights);

// The lamps of the settlements whose houses come down to the water: a few at the edge of each such place,
// found once for each (a few hundred readings of the terrain) and kept until another planet is given.
class ShoreLights {
public:
    void collect(const SettlementView& view, const Terrain& terrain, CivilizationEra era, SettlementState state, std::vector<WaterLight>& out);

private:
    const Terrain* terrain_ = nullptr;
    std::unordered_map<int, std::vector<dvec3>> spots_;   // directions from the planet's centre, in its own frame
};

}  // namespace wx
