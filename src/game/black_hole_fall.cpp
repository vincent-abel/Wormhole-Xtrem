#include "game/black_hole_fall.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"

namespace wx {

namespace {
constexpr double kLightKmS = 299792.458;
}

BlackHoleModel BlackHoleFall::model(const Galaxy& galaxy, const StarId& id, double mass, double spin) {
    const bool central = galaxy.isCentralBlackHole(id);
    BlackHoleModel m = blackHoleModel(mass, hashCombine(galaxy.seed(), CellKeyHash{}(id.cell), uint64_t(id.index)), central,
                                      central && galaxy.params().isMilkyWay);
    if (spin >= 0.0) {
        m.spin = spin;
        m.discInner = 0.5 * kerrIsco(m.spin);
    }
    return m;
}

dvec3 BlackHoleFall::discNormal(const Galaxy& galaxy, const StarId& id) {
    Rng rng(hashCombine(galaxy.seed(), CellKeyHash{}(id.cell), uint64_t(id.index), 0x4449534Bull));
    return normalize(dvec3(rng.range(-0.4, 0.4), 1.0, rng.range(-0.4, 0.4)));
}

// Dropped from rest at fallStartRs_, beta^2 = (1/r - 1/r0) / (1 - 1/r0) (Schwarzschild radii).
double BlackHoleFall::fallSpeed(const dvec3& sysKm, double radiusKm) const {
    if (!falling_) return 0.0;
    const double d = std::max(length(sysKm) / radiusKm, 1.0001), from = std::max(fallStartRs_, d + 1e-6);
    return std::sqrt(std::max(0.0, (1.0 / d - 1.0 / from) / (1.0 - 1.0 / from)));
}

void BlackHoleFall::fade(double dt) {
    if (!falling_) flash_ = std::max(0.0, flash_ - dt / 1.5);
}

HoleStep BlackHoleFall::update(double dt, const HoleSituation& at) {
    HoleStep step;
    step.sysKm = at.sysKm;
    step.rot = at.rot;
    danger_ = false;
    if (!at.system || at.system->star.cls != StarClass::BlackHole || at.hyperspace) {
        falling_ = false;
        return step;
    }
    const StarSystem& sys = *at.system;
    const double rs = radiusKm(sys);
    const double d = length(at.sysKm) / rs;
    if (falling_) {
        fallTime_ += dt;
        const double u = std::min(fallTime_ / kFallSeconds, 1.0);
        const dvec3 turned = Quat::axisAngle(discNormal(*at.galaxy, sys.id), (0.6 + 5.0 * u * u) * dt).rotate(at.sysKm);
        step.sysKm = normalize(turned) * (rs * (1.02 + (fallStartRs_ - 1.02) * std::pow(1.0 - u, 1.5)));
        const Basis b = basisFromQuat(at.rot);
        step.rot = quatLookAt(normalize(b.fwd + (normalize(-step.sysKm) - b.fwd) * std::min(1.0, 4.0 * dt)), b.up);
        flash_ = saturate((u - 0.75) / 0.25);
        if (u >= 1.0) {
            falling_ = false;
            flash_ = 1.0;
            step.exit = exit(at, step.rot);
        }
    } else if (d < kCaptureRadius) {
        falling_ = true;
        fallTime_ = 0;
        fallStartRs_ = d;
        step.captured = true;
    } else if (const double danger = model(*at.galaxy, sys.id, sys.star.mass, at.spin).dangerRs; d < danger) {
        danger_ = true;
        double pullKmS = std::min(0.35 * (danger - d) / (danger - kCaptureRadius) * length(at.sysKm), 0.5 * kLightKmS);
        step.sysKm -= normalize(at.sysKm) * (pullKmS * dt);
    }
    return step;
}

// The far mouth of a black hole is a pure function of that hole: a stellar one opens elsewhere in the
// same galaxy, the supermassive one in another galaxy. The ship comes out facing where it goes.
WormholeExit BlackHoleFall::exit(const HoleSituation& at, Quat& rot) const {
    const Galaxy& galaxy = *at.galaxy;
    const GalaxyDesc& frame = *at.frame;
    const StarId id = at.system->id;
    Rng rng(hashCombine(at.universe->seed(), GalaxyCellHash{}(frame.cell), CellKeyHash{}(id.cell), uint64_t(id.index), 0x574F524Dull));
    if (galaxy.isCentralBlackHole(id)) {
        for (int attempt = 0; attempt < 1000; ++attempt) {
            GalaxyCell cell{frame.cell.x + rng.rangeInt(-8, 8), frame.cell.y + rng.rangeInt(-8, 8), frame.cell.z + rng.rangeInt(-8, 8)};
            if (cell == frame.cell) continue;
            auto dest = at.universe->galaxyAt(cell);
            if (!dest) continue;
            // From the ship to the centre of that galaxy, in the frame of this one.
            const dvec3 to = frame.rot.conjugate().rotate(Universe::separation(frame, *dest)) - at.galLy;
            rot = quatLookAt(to, basisFromQuat(rot).up);
            WormholeExit out;
            out.jumpLy = to * (1.0 - 1.3 * dest->params.radius / length(to));
            out.label = "wormhole to " + dest->name;
            out.galaxy = std::move(*dest);
            return out;
        }
    }
    const double r = 0.75 * galaxy.radius() * std::sqrt(rng.uniform()), angle = rng.range(0, 2 * kPi);
    const dvec3 exitLy(r * std::cos(angle), galaxy.params().halfHeight * 0.04 * rng.range(-1, 1), r * std::sin(angle));
    rot = quatLookAt(exitLy - at.galLy, basisFromQuat(rot).up);
    return {std::nullopt, exitLy - at.galLy, "wormhole"};
}

}  // namespace wx
