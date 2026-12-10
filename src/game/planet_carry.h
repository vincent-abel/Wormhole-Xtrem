// What a turning planet carries along. Positions are kept in the frame of the system, which does not
// turn, so whatever stands on a planet or flies in its low air must be turned with it each time the
// world's clock moves: the pilot on the ground, the ship in the low air, and the ship parked there.
//
// PlanetCarrier keeps its own state: how much of its planet's turn the ship takes, and where the
// parked ship stands on its planet. Where the ship is comes with each call (CarrySituation), and so
// do the planet's spins; the new positions are returned, for the game to apply.
#pragma once

#include <optional>

#include "core/math.h"
#include "galaxy/system.h"

namespace wx {

// Where the ship is, as the carrying needs to know it.
struct CarrySituation {
    const Planet* planet = nullptr;     // the nearest planet of the system; null away from any (or between the stars)
    double altitudeKm = 0;              // above its ground
    bool held = false;                  // on foot or landed: the whole turn
    bool loose = false;                 // in a jump or falling into a black hole: none of it
};

// A planet's turn between two readings of the clock, about its centre.
struct PlanetTurn {
    dvec3 centreKm;
    Quat turn;

    dvec3 point(const dvec3& km) const { return centreKm + turn.rotate(km - centreKm); }
    dvec3 direction(const dvec3& d) const { return turn.rotate(d); }
    Quat attitude(const Quat& q) const { return (turn * q).normalized(); }
};

// A place and an attitude in the frame of the system.
struct CarriedPlace {
    dvec3 posKm;
    Quat rot;
};

class PlanetCarrier {
public:
    // Each frame, before the clock moves: the share of its planet's turn the ship takes. All of it on
    // the ground and in the low air, none in a jump, and a share that changes smoothly in between.
    void follow(const CarrySituation& at, double dt);
    // The share is no longer known (a system entered or left, the hour set): it is taken afresh.
    void forget() { carried_ = -1; }
    double carried() const { return carried_; }         // 0..1; negative: not known yet
    // The share the ship takes now: the one followed, or, when not known, the one of its height.
    double share(const CarrySituation& at) const;

    // A planet whose spin was `before` and is `now`, turned by `share` of the way (0..1) about the same
    // axis; none when the share is none, or too small a turn to tell its axis.
    static std::optional<PlanetTurn> turn(const dvec3& centreKm, const Quat& before, const Quat& now, double share);

    // The parked ship stands on its planet, of centre `centreKm`, whose spin is now `now`. The game
    // holds it in the frame of the system (`held`), which is right for one reading of the clock
    // only; so its place on the planet is kept here too, in the planet's own frame, and the place in
    // the system is worked out again from it each time: it does not drift, however long it waits. A
    // held place that is not the one returned last has been given by the game (the pilot left the
    // ship, or called it): that place is the one that counts, as it was when the spin was `before`.
    CarriedPlace settleParked(const CarriedPlace& held, const dvec3& centreKm, const Quat& before, const Quat& now);
    // Where the parked ship stands on its planet, in the planet's own frame, for saving.
    const dvec3& parkedBodyKm() const { return parkedBodyKm_; }
    const Quat& parkedBodyRot() const { return parkedBodyRot_; }
    // On loading: the place on the planet, and the one the game holds, taken as settled.
    void loadParked(const CarriedPlace& held, const dvec3& bodyKm, const Quat& bodyRot);

private:
    double carried_ = -1;
    dvec3 parkedBodyKm_;
    Quat parkedBodyRot_;
    CarriedPlace parkedSeen_;           // the place last returned by settleParked
};

}  // namespace wx
