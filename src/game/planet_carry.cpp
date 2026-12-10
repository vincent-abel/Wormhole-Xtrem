#include "game/planet_carry.h"

#include <cmath>

#include "galaxy/spin.h"

namespace wx {

void PlanetCarrier::follow(const CarrySituation& at, double dt) {
    if (!at.planet) {
        carried_ = -1;
        return;
    }
    const double wanted = at.held ? 1.0 : (at.loose ? 0.0 : carriedShare(*at.planet, at.altitudeKm));
    carried_ = carried_ < 0 || at.held ? wanted : carried_ + clampd(wanted - carried_, -2.0 * dt, 2.0 * dt);
}

double PlanetCarrier::share(const CarrySituation& at) const {
    if (carried_ >= 0) return carried_;
    return at.held ? 1.0 : (at.planet ? carriedShare(*at.planet, at.altitudeKm) : 0.0);
}

std::optional<PlanetTurn> PlanetCarrier::turn(const dvec3& centreKm, const Quat& before, const Quat& now, double share) {
    if (share <= 0) return std::nullopt;
    Quat turn = (now * before.conjugate()).normalized();
    if (share < 1) {
        // A part of the turn: about the same axis, by that share of the angle.
        const dvec3 axis(turn.x, turn.y, turn.z);
        const double sine = length(axis);
        if (sine < 1e-15) return std::nullopt;
        const double angle = 2.0 * std::atan2(sine, std::fabs(turn.w));
        turn = Quat::axisAngle(axis / (turn.w < 0 ? -sine : sine), angle * share);
    }
    return PlanetTurn{centreKm, turn};
}

CarriedPlace PlanetCarrier::settleParked(const CarriedPlace& held, const dvec3& centreKm, const Quat& before, const Quat& now) {
    auto same = [](const Quat& a, const Quat& b) { return a.w == b.w && a.x == b.x && a.y == b.y && a.z == b.z; };
    const bool moved = held.posKm.x != parkedSeen_.posKm.x || held.posKm.y != parkedSeen_.posKm.y || held.posKm.z != parkedSeen_.posKm.z ||
                       !same(held.rot, parkedSeen_.rot);
    if (moved) {
        const Quat was = before.conjugate();
        parkedBodyKm_ = was.rotate(held.posKm - centreKm);
        parkedBodyRot_ = (was * held.rot).normalized();
    }
    parkedSeen_ = {centreKm + now.rotate(parkedBodyKm_), (now * parkedBodyRot_).normalized()};
    return parkedSeen_;
}

void PlanetCarrier::loadParked(const CarriedPlace& held, const dvec3& bodyKm, const Quat& bodyRot) {
    parkedSeen_ = held;
    parkedBodyKm_ = bodyKm;
    parkedBodyRot_ = bodyRot;
}

}  // namespace wx
