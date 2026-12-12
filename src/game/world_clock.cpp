#include "game/world_clock.h"

#include <cmath>

#include "core/format.h"

namespace wx {

std::string WorldClock::hourText(const Planet& p, const Quat& spin, const dvec3& posKm) const {
    const double hour = solarHour(p, clock_, spin.conjugate().rotate(normalize(posKm - p.posKm)));
    const int minutes = int(std::lround(hour * 60.0)) % (24 * 60);
    return fmt("%02d:%02d", minutes / 60, minutes % 60);
}

std::optional<WorldClock::SceneHour> WorldClock::sceneHour(double asked, const std::string& planetType, const std::string& scene) {
    double hour = asked;
    if (hour < 0 && planetType == "nightcity") hour = 0.5;
    const bool footScene = scene == "city" || scene == "gate" || scene == "gatetour" || scene == "ship" || scene == "portrait" || scene == "model";
    // The scenes on foot in a city have their own light (see Game::placeScene); the others see it in the morning.
    if (hour < 0 && planetType == "city" && !footScene) hour = 10.0;
    if (hour < 0 && scene.rfind("resource", 0) == 0) hour = 9.5;
    // A landing on the vista of a world (Terrain::vista) is shown in the morning, the low sun drawing out its relief.
    if (hour < 0 && scene == "surface") hour = 9.5;
    if (hour < 0) return std::nullopt;
    hour = std::fmod(std::fmod(hour, 24.0) + 24.0, 24.0);
    // Unless an hour was asked, the demonstration starts early in the morning (or in the evening), so
    // that the minute of flight and the walk to the gate, which are hours on a world that turns fast,
    // all pass by day (or by night).
    return SceneHour{hour, asked >= 0 ? hour : (planetType == "nightcity" ? 19.5 : 7.5)};
}

}  // namespace wx
