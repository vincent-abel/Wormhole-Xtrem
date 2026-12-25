// Black holes: the game's side of the hole near the ship (game/black_hole_fall.h), and the distance
// that sets the ship's speed.
#include "game/game.h"

namespace wx {

double Game::blackHoleRadiusKm() const { return BlackHoleFall::radiusKm(system_); }

BlackHoleModel Game::holeModel(const StarId& id, double mass) const { return BlackHoleFall::model(*galaxy_, id, mass, opt_.bhSpin); }

dvec3 Game::blackHoleDiskNormal() const { return BlackHoleFall::discNormal(*galaxy_, system_.id); }

double Game::fallSpeed() const { return hole_.fallSpeed(sysKm_, blackHoleRadiusKm()); }

HoleSituation Game::holeSituation() const {
    HoleSituation at;
    at.galaxy = galaxy_.get();
    at.system = inSystem_ ? &system_ : nullptr;
    at.hyperspace = hyperdrive_.phase() == Drive::Hyper;
    at.spin = opt_.bhSpin;
    at.sysKm = sysKm_;
    at.rot = rot_;
    at.universe = &universe_;
    at.frame = &frame_;
    at.galLy = gal_;
    return at;
}

// The hole pulls the ship, or drops it down to the wormhole, which throws it away with a forced jump.
void Game::updateBlackHole(double dt) {
    const HoleStep step = hole_.update(dt, holeSituation());
    sysKm_ = step.sysKm;
    rot_ = step.rot;
    if (step.captured) {
        hyperdrive_.halt();
        synth_->trigger(Sound::Capture);
    }
    if (step.exit) {
        if (step.exit->galaxy) {
            startJumpBy(step.exit->jumpLy, step.exit->label, true, *step.exit->galaxy);
            return;
        }
        startJumpBy(step.exit->jumpLy, step.exit->label, true);
    }
}

dvec3 Game::wormholePosKm() const {
    if (!inSystem_ || !system_.wormhole) return {};
    const OrbitalWormhole& wh = *system_.wormhole;
    if (wh.cityOrbital && wh.hostPlanet >= 0 && wh.hostPlanet < int(system_.planets.size())) {
        const Planet& p = system_.planets[size_t(wh.hostPlanet)];
        return p.posKm + spin(wh.hostPlanet).rotate(wh.localOffsetKm);
    }
    return wh.posKm;
}

void Game::updateWormhole(double dt) {
    wormholeCooldown_ = std::max(0.0, wormholeCooldown_ - dt);
    if (!inSystem_ || !system_.wormhole || onFoot_ || hyperdrive_.phase() != Drive::Normal || hole_.falling()) return;
    if (wormholeCooldown_ > 0.0) return;
    const OrbitalWormhole& wh = *system_.wormhole;
    if (length(sysKm_ - wormholePosKm()) < wh.radiusKm) {
        wormholeCooldown_ = 8.0;
        const dvec3 destArrivalKm = wh.destPosKm + normalize(dvec3(1.0, 0.3, 0.5)) * (4.0 * wh.radiusKm);
        const dvec3 destGalLy = wh.destStarPos + destArrivalKm / kLyKm;
        synth_->trigger(Sound::Capture);
        startJumpBy(destGalLy - gal_, "wormhole to " + wh.destName, true);
    }
}

// Distance to the nearest thing the ship could run into. Speed is proportional to it, so the ship
// slows down by itself when it gets close to a star, a planet or the ground.
double Game::referenceDistanceLy(int* nearestPlanet, double* altitudeKm) const {
    if (nearestPlanet) *nearestPlanet = -1;
    if (altitudeKm) *altitudeKm = 1e30;
    if (inSystem_) {
        double best = std::max(length(sysKm_) - system_.star.radius * kSolarRadiusKm, 1.0);
        for (const Planet& p : system_.planets) {
            double rough = length(sysKm_ - p.posKm) - p.radiusKm;
            if (rough > best) continue;
            double alt = shipAltitudeKm(p.index, sysKm_);
            if (alt < best) {
                best = alt;
                if (nearestPlanet) *nearestPlanet = p.index;
                if (altitudeKm) *altitudeKm = alt;
            }
        }
        return std::max(best, 0.002) / kLyKm;
    }
    if (nearestStar_) return std::max(nearestStar_->distance, 1e-4);
    return std::max(galaxy_->radius() / 20.0, 0.5 * galaxy_->distanceOutside(gal_));
}

}  // namespace wx
