#include "render/water_lights.h"

#include <algorithm>
#include <cmath>

#include "planet/settlements.h"
#include "planet/terrain.h"
#include "render/settlement_renderer.h"

namespace wx {

namespace {

constexpr double kShoreLightsWithinKm = 4.0;   // the places further off are a few pixels across
constexpr double kLampHighKm = 0.006;          // over the ground of the place
constexpr int kSpotsPerPlace = 6;

}  // namespace

void keepNearestWaterLights(std::vector<WaterLight>& lights) {
    if (lights.size() <= size_t(kMaxWaterLights)) return;
    std::nth_element(lights.begin(), lights.begin() + kMaxWaterLights, lights.end(),
                     [](const WaterLight& a, const WaterLight& b) { return dot(a.relKm, a.relKm) < dot(b.relKm, b.relKm); });
    lights.resize(size_t(kMaxWaterLights));
}

void ShoreLights::collect(const SettlementView& view, const Terrain& terrain, CivilizationEra era, SettlementState state, std::vector<WaterLight>& out) {
    if (&terrain != terrain_) {
        terrain_ = &terrain;
        spots_.clear();
    }
    // Only a lived-in place of an era with lamps lights its streets.
    if (era < CivilizationEra::Medieval || state == SettlementState::Ruins || state == SettlementState::Wild) return;
    const dvec3 up = normalize(-view.centreKm);
    const double night = 1.0 - smoothstep(-0.10, 0.18, dot(up, view.sunDir));
    if (night <= 0.0) return;
    const double radiusKm = view.planetRadiusKm;
    const std::vector<Settlement>& list = terrain.settlements().list();
    // The colour of their lamps, as bright as the lit windows and street lamps of the place seen together.
    static const float kLamp[5][3] = {{0, 0, 0}, {0, 0, 0}, {1.0f, 0.50f, 0.18f}, {1.0f, 0.62f, 0.28f}, {0.80f, 0.90f, 1.0f}};
    const float* lamp = kLamp[std::clamp(int(era), 0, 4)];
    bool searched = false;
    for (const SettlementView::Place& place : view.places) {
        const double km = length(place.originKm);
        if (km > kShoreLightsWithinKm || place.id < 0 || size_t(place.id) >= list.size()) continue;
        auto found = spots_.find(place.id);
        if (found == spots_.end()) {
            if (searched) continue;          // one place a frame
            searched = true;
            // Round its edge and halfway in: the spots on land with water a few tens of metres further out.
            const Settlement& s = list[size_t(place.id)];
            dvec3 east, north;
            settlementAxes(s.dir, east, north);
            auto beside = [&](const dvec3& dir, double angle, double metres) {
                return normalize(dir + (east * std::cos(angle) + north * std::sin(angle)) * (metres / (radiusKm * 1000.0)));
            };
            std::vector<dvec3> spots;
            for (double ring : {0.95, 0.6})
                for (int k = 0; k < 12 && int(spots.size()) < kSpotsPerPlace; ++k) {
                    const double angle = (k + 0.5 * ring) * kPi / 6.0;
                    const dvec3 at = beside(s.dir, angle, s.radiusM * ring);
                    if (terrain.waterDepth(at) > 0.0) continue;
                    if (terrain.waterDepth(beside(s.dir, angle, s.radiusM * ring + 45.0)) > 0.0 ||
                        terrain.waterDepth(beside(s.dir, angle, s.radiusM * ring + 110.0)) > 0.0)
                        spots.push_back(at);
                }
            found = spots_.emplace(place.id, std::move(spots)).first;
        }
        // Gone before the place is too small for its lamps to be told apart.
        const double fade = night * (1.0 - smoothstep(kShoreLightsWithinKm * 0.75, kShoreLightsWithinKm, km));
        const Settlement& s = list[size_t(place.id)];
        for (const dvec3& dir : found->second) {
            WaterLight light;
            light.relKm = view.centreKm + view.spin.rotate(dir * (radiusKm + s.heightKm + kLampHighKm));
            for (int i = 0; i < 3; ++i) light.rgb[i] = float(lamp[i] * 1.6 * fade);
            out.push_back(light);
        }
    }
}

}  // namespace wx
