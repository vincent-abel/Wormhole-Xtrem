// Advanced EVE-style triangulation probe integration with game state,
// player outpost beacons, and Find Earth pinpoint triangulation clue bonuses.
#include "game/game.h"

#include <algorithm>

#include "world/probe_scan.h"

namespace wx {

std::vector<int> Game::systemOutpostPlanets() const {
    std::vector<int> out;
    if (!inSystem_) return out;
    for (const auto& [key, base] : progress_.here().bases) {
        if (base.parcels.empty()) continue;
        if (!(key.galaxy == frame_.cell) || !(key.star == system_.id)) continue;
        if (key.planet < 0 || key.planet >= int(system_.planets.size())) continue;
        if (std::find(out.begin(), out.end(), key.planet) == out.end()) {
            out.push_back(key.planet);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

void Game::ScanLink::discoveredPinpoint(const PlanetKey& place, int probeHits) {
    game_.net_.publishScan(place);
    game_.naming_.propose(place);
    if (game_.findEarth().active && !game_.findEarth().earthFound &&
        place.galaxy == GalaxyCell{0, 0, 0} && game_.galaxy_) {
        const std::vector<Star> stars = game_.galaxy_->generateCell(place.star.cell);
        if (place.star.index < stars.size()) {
            const Star& s = stars[place.star.index];
            const StarSystem sys = generateSystem(*game_.galaxy_, place.star, s);
            if (place.planet >= 0 && place.planet < int(sys.planets.size())) {
                const Planet& p = sys.planets[size_t(place.planet)];
                const CivilizationProfile civ = classifyPlanet(p, place == game_.hubPlanetKey());
                if (isClueEligibleWorld(civ, p.gate)) {
                    const double precision = (probeHits >= 4) ? kPinpointCluePrecisionScale : 1.0;
                    game_.recordEarthClue(place, Galaxy::starPosition(place.star.cell, s), sys.name, precision);
                }
            }
        }
    }
}

}  // namespace wx
