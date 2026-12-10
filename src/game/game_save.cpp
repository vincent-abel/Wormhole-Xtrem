// Saving and loading the game.
#include "game/game.h"

namespace wx {

// Where positions are saved: the file given with --save-file, or the user's data directory.
std::string Game::savePath() const { return opt_.saveFile.empty() ? defaultSavePath() : opt_.saveFile; }

// F5: writes where the pilot is, with the seed of the universe, so that F9 or --load brings him back.
void Game::saveGame() {
    if (falling_) {
        notify("Cannot save while falling into a black hole");
        return;
    }
    settleParked(nullptr);
    SaveGame s;
    s.clock = clock_;
    s.parkedBodyKm = parkedBodyKm_;
    s.parkedBodyRot = parkedBodyRot_;
    s.seed = universe_.seed();
    s.galaxy = frame_.cell;
    s.gal = gal_;
    s.rot = rot_;
    s.inSystem = inSystem_;
    if (inSystem_) {
        s.star = system_.id;
        s.sysKm = sysKm_;
    }
    s.onFoot = onFoot_;
    s.footHeading = footHeading_;
    s.footPitch = footPitch_;
    s.parked = parked_.valid;
    s.parkedGalaxy = parked_.galaxy;
    s.parkedStar = parked_.system;
    s.parkedPlanet = parked_.planet;
    s.parkedKm = parked_.posKm;
    s.parkedRot = parked_.rot;
    s.throttle = throttle_;
    s.exposure = exposureGain_;
    s.chaseView = chaseView_;
    std::string error;
    if (writeSave(savePath(), s, error)) notify(fmt("Position saved  -  seed %llu", static_cast<unsigned long long>(s.seed)));
    else notify("Not saved: " + error);
}

// F9: goes back to the saved position, rebuilding the universe of its seed and its galaxy if they
// are not the current ones. Nothing changes when the file cannot be read or names a place that does
// not exist.
void Game::loadGame() {
    SaveGame s;
    std::string error;
    if (!readSave(savePath(), s, error) || !applySave(s, error)) {
        notify("Not loaded: " + error);
        return;
    }
    notify(fmt("Position loaded  -  seed %llu", static_cast<unsigned long long>(s.seed)));
}

// Puts the pilot where a save says, in the universe of its seed. Nothing changes, and `error` says
// why, when the save names a place that does not exist.
bool Game::applySave(const SaveGame& s, std::string& error) {
    const Universe universe(s.seed);
    const std::optional<GalaxyDesc> desc = universe.galaxyAt(s.galaxy);
    if (!desc) {
        error = "the saved galaxy does not exist";
        return false;
    }
    const bool sameGalaxy = s.seed == universe_.seed() && s.galaxy == frame_.cell;
    std::shared_ptr<const Galaxy> galaxy = sameGalaxy ? galaxy_ : std::make_shared<const Galaxy>(desc->params);
    std::vector<Star> cell;
    if (s.inSystem) {
        cell = galaxy->generateCell(s.star.cell);
        if (s.star.index >= cell.size()) {
            error = "the saved star does not exist";
            return false;
        }
    }

    // Whatever was going on stops.
    tour_ = Tour::Off;
    drive_ = Drive::Normal;
    hyperGalaxy_.reset();
    hyperForced_ = false;
    falling_ = danger_ = false;
    flash_ = 0;
    if (inSystem_) leaveSystem();
    onFoot_ = false;
    target_.reset();
    hoverStar_.reset();
    hoverGalaxy_.reset();
    hoverNebula_.reset();
    nearestStar_.reset();
    if (loading_) abandoned_.push_back(std::move(loading_->future));
    loading_.reset();

    if (s.seed != universe_.seed()) {
        universe_ = universe;
        far_ = std::make_unique<FarGalaxies>(universe_, *jobs_);
    }
    if (!sameGalaxy) {
        frame_ = *desc;
        galaxy_ = galaxy;
        stars_ = std::make_unique<Starfield>(buildGalaxyData(galaxy_), *jobs_);
    }
    gal_ = s.gal;
    rot_ = lastRot_ = s.rot.normalized();
    throttle_ = clampd(s.throttle, 0.02, 50.0);
    exposureGain_ = clampd(s.exposure, 0.01, 1000.0);
    chaseView_ = s.chaseView;
    parked_ = {s.parked, s.parkedGalaxy, s.parkedStar, s.parkedPlanet, s.parkedKm, s.parkedRot.normalized()};
    // Where the ship stands on its planet, in the planet's own frame: the save says it, or, for a save
    // made before planets turned, it is where the ship was from the centre of a planet that stood still.
    parkedSeenKm_ = parked_.posKm;
    parkedSeenRot_ = parked_.rot;
    parkedBodyKm_ = s.parkedBodyKm;
    parkedBodyRot_ = s.parkedBodyRot.normalized();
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
        parked_.valid = centre.has_value();
        if (centre) {
            parkedBodyKm_ = s.parkedKm - *centre;
            parkedBodyRot_ = parked_.rot;
        }
    }
    // The clock goes back to what the save read, unless it is the clock of a server.
    const bool ownClock = s.hasClock && !sharedClock();
    if (ownClock) {
        clock_ = s.clock;
        planets_->setClock(clock_);
    }
    if (s.inSystem) {
        const Star& star = cell[s.star.index];
        const dvec3 starPos = Galaxy::starPosition(s.star.cell, star);
        gal_ = starPos + s.sysKm / kLyKm;
        enterSystem({s.star, star, starPos, 0.0, 0.0});
        sysKm_ = s.sysKm;
        gal_ = system_.starPos + sysKm_ / kLyKm;
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        if (s.onFoot && nearPlanet_ >= 0 && isLandable(system_.planets[size_t(nearPlanet_)].type)) {
            onFoot_ = true;
            footHeading_ = normalize(s.footHeading);
            footPitch_ = clampd(s.footPitch, -1.4, 1.4);
        }
        if (!ownClock) {
            // The save's positions are those of another reading of the clock (or of planets that
            // stood still): the planets have turned since, and take along what was on them.
            std::vector<Quat> saved;
            for (const Planet& p : system_.planets) saved.push_back(s.hasClock ? planetSpin(p, s.clock) : Quat());
            if (nearPlanet_ >= 0) {
                // How high the pilot was, over the ground as the save had it.
                const Planet& p = system_.planets[size_t(nearPlanet_)];
                const dvec3 rel = sysKm_ - p.posKm;
                altitudeKm_ = length(rel) - p.radiusKm - planets_->terrain(nearPlanet_)->surfaceHeight(saved[size_t(nearPlanet_)].conjugate().rotate(normalize(rel)));
            }
            carried_ = -1;
            carryWithPlanets(saved);
            lastRot_ = rot_;
            referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        }
        syncCurrentPlanetState();
    }
    return true;
}

}  // namespace wx
