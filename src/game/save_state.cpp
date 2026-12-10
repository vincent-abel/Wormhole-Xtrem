#include "game/save_state.h"

#include "galaxy/spin.h"

namespace wx {

SaveGame captureSave(const SavedShip& ship, const SavedPlace& place, const SavedParking& parked, const SavedTime& time) {
    SaveGame s;
    s.clock = time.clock;
    s.parkedBodyKm = parked.bodyKm;
    s.parkedBodyRot = parked.bodyRot;
    s.seed = place.seed;
    s.galaxy = place.galaxy;
    s.gal = ship.gal;
    s.rot = ship.rot;
    s.inSystem = place.inSystem;
    if (place.inSystem) {
        s.star = place.star;
        s.sysKm = place.sysKm;
    }
    s.onFoot = place.onFoot;
    s.footHeading = place.footHeading;
    s.footPitch = place.footPitch;
    s.parked = parked.valid;
    s.parkedGalaxy = parked.galaxy;
    s.parkedStar = parked.system;
    s.parkedPlanet = parked.planet;
    s.parkedKm = parked.posKm;
    s.parkedRot = parked.rot;
    s.throttle = ship.throttle;
    s.exposure = ship.exposure;
    s.chaseView = ship.chaseView;
    return s;
}

bool restoreSave(const SaveGame& s, const LoadingInto& into, SaveRestore& out, std::string& error) {
    const Universe universe(s.seed);
    const std::optional<GalaxyDesc> desc = universe.galaxyAt(s.galaxy);
    if (!desc) {
        error = "the saved galaxy does not exist";
        return false;
    }
    const bool sameGalaxy = s.seed == into.seed && s.galaxy == into.galaxy && into.galaxyModel;
    std::shared_ptr<const Galaxy> galaxy = sameGalaxy ? into.galaxyModel : std::make_shared<const Galaxy>(desc->params);
    std::vector<Star> cell;
    if (s.inSystem) {
        cell = galaxy->generateCell(s.star.cell);
        if (s.star.index >= cell.size()) {
            error = "the saved star does not exist";
            return false;
        }
    }

    SaveRestore r;
    r.universe = universe;
    r.newUniverse = s.seed != into.seed;
    r.galaxy = *desc;
    r.galaxyModel = galaxy;
    r.newGalaxy = !sameGalaxy;
    r.ship = {s.gal, s.rot.normalized(), clampd(s.throttle, 0.02, 50.0), clampd(s.exposure, 0.01, 1000.0), s.chaseView};

    r.parked = {s.parked, s.parkedGalaxy, s.parkedStar, s.parkedPlanet, s.parkedKm, s.parkedRot.normalized(), s.parkedBodyKm, s.parkedBodyRot.normalized()};
    // Where the ship stands on its planet, in the planet's own frame: the save says it, or, for a save
    // made before planets turned, it is where the ship was from the centre of a planet that stood still.
    if (s.parked && !s.hasClock) {
        std::optional<dvec3> centre;
        std::shared_ptr<const Galaxy> there = s.parkedGalaxy == s.galaxy ? galaxy : nullptr;
        if (!there)
            if (const std::optional<GalaxyDesc> other = universe.galaxyAt(s.parkedGalaxy)) there = std::make_shared<const Galaxy>(other->params);
        if (there) {
            const std::vector<Star> stars = there->generateCell(s.parkedStar.cell);
            if (s.parkedStar.index < stars.size()) {
                const StarSystem sys = generateSystem(*there, s.parkedStar, stars[s.parkedStar.index]);
                if (s.parkedPlanet >= 0 && s.parkedPlanet < int(sys.planets.size())) centre = sys.planets[size_t(s.parkedPlanet)].posKm;
            }
        }
        r.parked.valid = centre.has_value();
        if (centre) {
            r.parked.bodyKm = s.parkedKm - *centre;
            r.parked.bodyRot = r.parked.rot;
        }
    }

    // The clock goes back to what the save read, unless it is the clock of a server.
    const bool ownClock = s.hasClock && !into.sharedClock;
    if (ownClock) r.clock = s.clock;

    if (s.inSystem) {
        SaveRestore::System sys;
        sys.id = s.star;
        sys.star = cell[s.star.index];
        sys.starPos = Galaxy::starPosition(s.star.cell, sys.star);
        sys.sysKm = s.sysKm;
        sys.onFoot = s.onFoot;
        sys.footHeading = normalize(s.footHeading);
        sys.footPitch = clampd(s.footPitch, -1.4, 1.4);
        sys.planetsTurned = !ownClock;
        if (s.hasClock) sys.savedClock = s.clock;
        r.system = sys;
    }
    out = std::move(r);
    return true;
}

std::vector<Quat> SaveRestore::System::spinsAtSave(const std::vector<Planet>& planets) const {
    std::vector<Quat> spins;
    for (const Planet& p : planets) spins.push_back(savedClock ? planetSpin(p, *savedClock) : Quat());
    return spins;
}

std::string savePathFor(const std::string& chosen) { return chosen.empty() ? defaultSavePath() : chosen; }

}  // namespace wx
