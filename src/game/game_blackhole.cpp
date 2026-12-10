// Black holes: the model of the hole near the ship, the fall and the wormhole that ejects it.
#include "game/game.h"

namespace wx {

double Game::blackHoleRadiusKm() const { return system_.star.radius * kSolarRadiusKm; }

BlackHoleModel Game::holeModel(const StarId& id, double mass) const {
    const bool central = galaxy_->isCentralBlackHole(id);
    BlackHoleModel m = blackHoleModel(mass, hashCombine(galaxy_->seed(), CellKeyHash{}(id.cell), uint64_t(id.index)), central,
                                      central && galaxy_->params().isMilkyWay);
    if (opt_.bhSpin >= 0.0) {
        m.spin = opt_.bhSpin;
        m.discInner = 0.5 * kerrIsco(m.spin);
    }
    return m;
}

dvec3 Game::blackHoleDiskNormal() const {
    Rng rng(hashCombine(galaxy_->seed(), CellKeyHash{}(system_.id.cell), uint64_t(system_.id.index), 0x4449534Bull));
    return normalize(dvec3(rng.range(-0.4, 0.4), 1.0, rng.range(-0.4, 0.4)));
}

// Speed of the falling ship, as a fraction of c, past the observers at rest where it is: dropped from
// rest at fallStartRs_, beta^2 = (1/r - 1/r0) / (1 - 1/r0) (Schwarzschild radii).
double Game::fallSpeed() const {
    if (!falling_) return 0.0;
    const double d = std::max(length(sysKm_) / blackHoleRadiusKm(), 1.0001), from = std::max(fallStartRs_, d + 1e-6);
    return std::sqrt(std::max(0.0, (1.0 / d - 1.0 / from) / (1.0 - 1.0 / from)));
}

// Gravity of the black hole of the current system. Inside its danger radius the ship drifts inwards, at most
// at half the speed of light, so full thrust still escapes. Inside kCaptureRadius it is lost: it
// spirals down to the horizon and leaves through a wormhole.
void Game::updateBlackHole(double dt) {
    danger_ = false;
    if (!inSystem_ || system_.star.cls != StarClass::BlackHole || drive_ == Drive::Hyper) {
        falling_ = false;
        return;
    }
    const double rs = blackHoleRadiusKm();
    const double d = length(sysKm_) / rs;
    if (falling_) {
        fallTime_ += dt;
        const double u = std::min(fallTime_ / kFallSeconds, 1.0);
        const dvec3 turned = Quat::axisAngle(blackHoleDiskNormal(), (0.6 + 5.0 * u * u) * dt).rotate(sysKm_);
        sysKm_ = normalize(turned) * (rs * (1.02 + (fallStartRs_ - 1.02) * std::pow(1.0 - u, 1.5)));
        const Basis b = basisFromQuat(rot_);
        rot_ = quatLookAt(normalize(b.fwd + (normalize(-sysKm_) - b.fwd) * std::min(1.0, 4.0 * dt)), b.up);
        flash_ = saturate((u - 0.75) / 0.25);
        if (u >= 1.0) ejectThroughWormhole();
    } else if (d < kCaptureRadius) {
        falling_ = true;
        fallTime_ = 0;
        fallStartRs_ = d;
        drive_ = Drive::Normal;
        synth_->trigger(Sound::Capture);
    } else if (const double danger = blackHole().dangerRs; d < danger) {
        danger_ = true;
        double pullKmS = std::min(0.35 * (danger - d) / (danger - kCaptureRadius) * length(sysKm_), 0.5 * kLightSpeedKmS);
        sysKm_ -= normalize(sysKm_) * (pullKmS * dt);
    }
}

// The far mouth of a black hole is a pure function of that hole: a stellar one opens elsewhere in the
// same galaxy, the supermassive one in another galaxy.
void Game::ejectThroughWormhole() {
    falling_ = false;
    flash_ = 1.0;
    const StarId id = system_.id;
    Rng rng(hashCombine(universe_.seed(), GalaxyCellHash{}(frame_.cell), CellKeyHash{}(id.cell), uint64_t(id.index), 0x574F524Dull));
    if (galaxy_->isCentralBlackHole(id)) {
        for (int attempt = 0; attempt < 1000; ++attempt) {
            GalaxyCell cell{frame_.cell.x + rng.rangeInt(-8, 8), frame_.cell.y + rng.rangeInt(-8, 8), frame_.cell.z + rng.rangeInt(-8, 8)};
            if (cell == frame_.cell) continue;
            auto dest = universe_.galaxyAt(cell);
            if (!dest) continue;
            const dvec3 to = galaxyCenter(*dest) - gal_;
            hyperGalaxy_ = *dest;
            beginLoad(*dest);
            rot_ = quatLookAt(to, basisFromQuat(rot_).up);   // come out facing the galaxy
            startJumpBy(to * (1.0 - 1.3 * dest->params.radius / length(to)), "wormhole to " + dest->name, true);
            return;
        }
    }
    const double r = 0.75 * galaxy_->radius() * std::sqrt(rng.uniform()), angle = rng.range(0, 2 * kPi);
    const dvec3 exit(r * std::cos(angle), galaxy_->params().halfHeight * 0.04 * rng.range(-1, 1), r * std::sin(angle));
    rot_ = quatLookAt(exit - gal_, basisFromQuat(rot_).up);
    startJumpBy(exit - gal_, "wormhole", true);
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
            double alt = planets_->altitude(p.index, sysKm_);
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
