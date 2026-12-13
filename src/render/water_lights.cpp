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
constexpr int kShoreBearings = 16;
constexpr double kShoreReachM = 1500.0;        // water further off than this past the edge is too low in its view
constexpr int kShadeOctaves = 14;              // the ground to a few metres: enough to tell a bank from a hill
constexpr int kShadeReadsPerFrame = 6;         // lamps read again each frame, the others keep their last

}  // namespace

double waterLightDistanceKm(const WaterLight& light) {
    const dvec3 d = light.toKm - light.relKm;
    const double len2 = dot(d, d), t = len2 > 0.0 ? std::clamp(-dot(light.relKm, d) / len2, 0.0, 1.0) : 0.0;
    return length(light.relKm + d * t);
}

void hideBehindBridges(WaterLights& lights) {
    for (WaterLight& light : lights.lights) {
        if (light.deck >= 0) continue;
        double nearest = 1e300;
        for (const WaterBridge& b : lights.bridges) {
            const double km = length(light.relKm - b.centreKm);
            if (km < b.reachKm && km < nearest) {
                nearest = km;
                light.deck = b.first;
                light.decks = b.count;
            }
        }
    }
}

void keepNearestWaterLights(std::vector<WaterLight>& lights) {
    if (lights.size() <= size_t(kMaxWaterLights)) return;
    std::nth_element(lights.begin(), lights.begin() + kMaxWaterLights, lights.end(),
                     [](const WaterLight& a, const WaterLight& b) { return waterLightDistanceKm(a) < waterLightDistanceKm(b); });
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
            // Round its edge, on the sides that look down on water within reach: their street lamps are
            // mirrored in it from there, unless the ground between hides them (WaterLightTerrainShade).
            const Settlement& s = list[size_t(place.id)];
            dvec3 east, north;
            settlementAxes(s.dir, east, north);
            auto beside = [&](const dvec3& dir, double angle, double metres) {
                return normalize(dir + (east * std::cos(angle) + north * std::sin(angle)) * (metres / (radiusKm * 1000.0)));
            };
            std::vector<std::pair<double, int>> facing;   // metres to the water past the edge, by bearing
            for (int k = 0; k < kShoreBearings; ++k) {
                const double angle = k * 2.0 * kPi / kShoreBearings;
                for (double m = 0.0; m <= kShoreReachM; m += m < 200.0 ? 25.0 : 60.0) {
                    double water = 0;
                    if (terrain.rawHeight(beside(s.dir, angle, s.radiusM + m), kShadeOctaves, water) < water) {
                        facing.emplace_back(m, k);
                        break;
                    }
                }
            }
            std::sort(facing.begin(), facing.end());
            std::vector<dvec3> spots;
            for (const auto& [m, k] : facing) {
                if (int(spots.size()) >= kSpotsPerPlace) break;
                const double ring = spots.size() % 2 == 0 ? 0.95 : 0.7;
                const dvec3 at = beside(s.dir, k * 2.0 * kPi / kShoreBearings, s.radiusM * ring);
                if (terrain.waterDepth(at) <= 0.0) spots.push_back(at);
            }
            found = spots_.emplace(place.id, std::move(spots)).first;
        }
        // Gone before the place is too small for its lamps to be told apart.
        const double fade = night * (1.0 - smoothstep(kShoreLightsWithinKm * 0.75, kShoreLightsWithinKm, km));
        const Settlement& s = list[size_t(place.id)];
        for (const dvec3& dir : found->second) {
            WaterLight light;
            light.relKm = view.centreKm + view.spin.rotate(dir * (radiusKm + s.heightKm + kLampHighKm));
            light.toKm = light.relKm;
            for (int i = 0; i < 3; ++i) light.rgb[i] = float(lamp[i] * 1.1 * fade);
            out.push_back(light);
        }
    }
}

// How much of a lamp the water in front of the eye sees past the ground, 0 to 1. The streak of a lamp
// lies on the water from where it mirrors the lamp on still water towards the eye: from a few points of
// it, the way up to the lamp is followed over the ground.
double WaterLightTerrainShade::reckon(const dvec3& eye, const dvec3& lamp, const Terrain& terrain, double radiusKm) const {
    const dvec3 eyeDir = normalize(eye), lampDir = normalize(lamp);
    const double eyeH = length(eye) - radiusKm, lampH = length(lamp) - radiusKm;
    auto mirrorAt = [&](double level) {
        const double e = std::max(eyeH - level, 1e-4), h = std::max(lampH - level, 1e-4);
        return normalize(eyeDir + (lampDir - eyeDir) * (e / (e + h)));
    };
    double water = 0;
    double level = terrain.rawHeight(normalize(eyeDir + lampDir), kShadeOctaves, water);
    level = std::max(level, water);
    for (int pass = 0; pass < 2; ++pass) {
        const double ground = terrain.rawHeight(mirrorAt(level), kShadeOctaves, water);
        if (water > ground) level = water;
    }
    const dvec3 mirror = mirrorAt(level);
    double sum = 0;
    int count = 0;
    for (double towardsEye : {0.0, 0.3, 0.6}) {
        const dvec3 dir = normalize(mirror + (eyeDir - mirror) * towardsEye);
        const double ground = terrain.rawHeight(dir, kShadeOctaves, water);
        if (water <= ground) continue;          // the streak does not reach that far on the water
        const dvec3 from = dir * (radiusKm + water);
        const double acrossKm = length(lampDir - dir) * radiusKm;
        double shown = 1.0;
        for (int k = 1; k < 10 && shown > 0.0; ++k) {
            const double t = k / 10.0;
            // The lamp's own ground, the last twenty metres, is its post's affair.
            if ((1.0 - t) * acrossKm < 0.02) break;
            const dvec3 q = from + (lamp - from) * t;
            const double clear = length(q) - radiusKm - terrain.rawHeight(normalize(q), kShadeOctaves);
            shown = std::min(shown, smoothstep(-0.0015, 0.0015, clear));
        }
        sum += shown;
        ++count;
    }
    return count > 0 ? sum / count : 1.0;
}

void WaterLightTerrainShade::apply(const SettlementView& view, const Terrain& terrain, std::vector<WaterLight>& lights) {
    if (&terrain != terrain_) {
        terrain_ = &terrain;
        seen_.clear();
    }
    ++frame_;
    const Quat unspin = view.spin.conjugate();
    const dvec3 eye = unspin.rotate(-view.centreKm);
    const double radiusKm = view.planetRadiusKm;
    // The nearest first, so that the budget goes to the lamps that show most.
    std::vector<size_t> order(lights.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return waterLightDistanceKm(lights[a]) < waterLightDistanceKm(lights[b]); });
    int reads = 0;
    for (size_t i : order) {
        WaterLight& light = lights[i];
        const dvec3 lamp = unspin.rotate(0.5 * (light.relKm + light.toKm) - view.centreKm);
        const uint64_t key = (uint64_t(int64_t(std::floor(lamp.x * 1000.0)) & 0x1FFFFF) << 42) |
                             (uint64_t(int64_t(std::floor(lamp.y * 1000.0)) & 0x1FFFFF) << 21) |
                             uint64_t(int64_t(std::floor(lamp.z * 1000.0)) & 0x1FFFFF);
        auto found = seen_.find(key);
        const double awayKm = length(lamp - eye);
        const bool stale = found == seen_.end() || length(found->second.eye - eye) > std::max(0.004, 0.03 * awayKm);
        if (stale && (found == seen_.end() || reads < kShadeReadsPerFrame)) {
            ++reads;
            Seen s{eye, reckon(eye, lamp, terrain, radiusKm), frame_};
            found = seen_.insert_or_assign(key, s).first;
        }
        found->second.frame = frame_;
        for (float& c : light.rgb) c *= float(found->second.shown);
    }
    // Forget the lamps not seen for a while.
    if (frame_ % 120 == 0)
        for (auto it = seen_.begin(); it != seen_.end();) it = frame_ - it->second.frame > 240 ? seen_.erase(it) : std::next(it);
}

}  // namespace wx
