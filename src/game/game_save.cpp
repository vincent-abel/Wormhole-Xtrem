// Saving and loading the game: the game hands its pieces to the save (game/save_state.h), and gives
// what a save puts back to its parts.
#include "game/game.h"

namespace wx {

// F5: writes where the pilot is, with the seed of the universe, so that F9 or --load brings him back.
void Game::saveGame() {
    if (falling_) {
        notify("Cannot save while falling into a black hole");
        return;
    }
    settleParked(nullptr);
    const SaveGame s = captureSave({gal_, rot_, throttle_, exposureGain_, chaseView_},
                                   {universe_.seed(), frame_.cell, inSystem_, system_.id, sysKm_, onFoot_, footHeading_, footPitch_},
                                   {parked_.valid, parked_.galaxy, parked_.system, parked_.planet, parked_.posKm, parked_.rot, parkedBodyKm_, parkedBodyRot_},
                                   {clock_});
    std::string error;
    if (writeSave(savePathFor(opt_.saveFile), s, error)) notify(fmt("Position saved  -  seed %llu", static_cast<unsigned long long>(s.seed)));
    else notify("Not saved: " + error);
}

// F9: goes back to the saved position, rebuilding the universe of its seed and its galaxy if they
// are not the current ones. Nothing changes when the file cannot be read or names a place that does
// not exist.
void Game::loadGame() {
    SaveGame s;
    std::string error;
    if (!readSave(savePathFor(opt_.saveFile), s, error) || !applySave(s, error)) {
        notify("Not loaded: " + error);
        return;
    }
    notify(fmt("Position loaded  -  seed %llu", static_cast<unsigned long long>(s.seed)));
}

// Puts the pilot where a save says, in the universe of its seed. Nothing changes, and `error` says
// why, when the save names a place that does not exist.
bool Game::applySave(const SaveGame& s, std::string& error) {
    SaveRestore r;
    if (!restoreSave(s, {universe_.seed(), frame_.cell, galaxy_, sharedClock()}, r, error)) return false;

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

    if (r.newUniverse) {
        universe_ = r.universe;
        far_ = std::make_unique<FarGalaxies>(universe_, *jobs_);
    }
    if (r.newGalaxy) {
        frame_ = r.galaxy;
        galaxy_ = r.galaxyModel;
        stars_ = std::make_unique<Starfield>(buildGalaxyData(galaxy_), *jobs_);
    }
    gal_ = r.ship.gal;
    rot_ = lastRot_ = r.ship.rot;
    throttle_ = r.ship.throttle;
    exposureGain_ = r.ship.exposure;
    chaseView_ = r.ship.chaseView;
    parked_ = {r.parked.valid, r.parked.galaxy, r.parked.system, r.parked.planet, r.parked.posKm, r.parked.rot};
    parkedSeenKm_ = parked_.posKm;
    parkedSeenRot_ = parked_.rot;
    parkedBodyKm_ = r.parked.bodyKm;
    parkedBodyRot_ = r.parked.bodyRot;
    if (r.clock) {
        clock_ = *r.clock;
        planets_->setClock(clock_);
    }
    if (r.system) {
        const SaveRestore::System& sys = *r.system;
        gal_ = sys.starPos + sys.sysKm / kLyKm;
        enterSystem({sys.id, sys.star, sys.starPos, 0.0, 0.0});
        sysKm_ = sys.sysKm;
        gal_ = system_.starPos + sysKm_ / kLyKm;
        referenceDistanceLy(&nearPlanet_, &altitudeKm_);
        if (sys.onFoot && nearPlanet_ >= 0 && isLandable(system_.planets[size_t(nearPlanet_)].type)) {
            onFoot_ = true;
            footHeading_ = sys.footHeading;
            footPitch_ = sys.footPitch;
        }
        if (sys.planetsTurned) {
            // The save's positions are those of another reading of the clock (or of planets that
            // stood still): the planets have turned since, and take along what was on them.
            const std::vector<Quat> saved = sys.spinsAtSave(system_.planets);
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
