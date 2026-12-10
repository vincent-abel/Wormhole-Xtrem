// The black hole near the ship: its pull inside the danger radius, the fall once the ship has passed the
// point of no return, and the wormhole at the bottom of the fall, which throws the ship elsewhere in its
// galaxy or, from the supermassive hole at the centre of a galaxy, into another galaxy.
//
// The fall keeps its own state. What it needs of the game comes with each call (HoleSituation); what it
// does to the ship comes back from update() as a HoleStep: where the hole leaves the ship, whether the
// fall has just begun, and where the wormhole opens once it has ended. The game moves the ship.
#pragma once

#include <optional>
#include <string>

#include "core/math.h"
#include "galaxy/black_hole.h"
#include "galaxy/galaxy.h"
#include "galaxy/system.h"
#include "galaxy/universe.h"

namespace wx {

// Black holes, in Schwarzschild radii: gravity pulls inside the danger radius of the hole (twice its
// innermost stable orbit, or further out where its tides would tear the ship: see BlackHoleModel), and
// inside the innermost stable orbit neither the engines nor the hyperdrive can pull the ship out.
inline constexpr double kCaptureRadius = kIscoRs;
inline constexpr double kFallSeconds = 5.0;

// Where the ship is, as the hole needs to know it.
struct HoleSituation {
    const Galaxy* galaxy = nullptr;         // the galaxy the ship is in
    const StarSystem* system = nullptr;     // the system the ship is in; null between the stars
    bool hyperspace = false;                // the hyperdrive is on: no hole holds the ship
    double spin = -1.0;                     // forced on every hole when >= 0 (--bh-spin)
    dvec3 sysKm;                            // the ship, from the star of its system
    Quat rot;                               // and its attitude
    // Where the far mouth of the wormhole opens: the universe, the galaxy the ship is in as the universe
    // places it, and the ship in that galaxy.
    const Universe* universe = nullptr;
    const GalaxyDesc* frame = nullptr;
    dvec3 galLy;
};

// The far mouth of the wormhole: a forced jump, in the frame of the galaxy the ship is in.
struct WormholeExit {
    std::optional<GalaxyDesc> galaxy;       // another galaxy, to be loaded; the jump changes frame on the way
    dvec3 jumpLy;
    std::string label;
};

// What the hole does to the ship in a frame.
struct HoleStep {
    dvec3 sysKm;                            // where it leaves the ship
    Quat rot;
    bool captured = false;                  // the fall has just begun: the drives are cut
    std::optional<WormholeExit> exit;       // the fall has just ended, through the wormhole
};

class BlackHoleFall {
public:
    // The model of a black hole of a galaxy, its spin forced when spin >= 0.
    static BlackHoleModel model(const Galaxy& galaxy, const StarId& id, double mass, double spin = -1.0);
    // The axis of the disc of the hole of a system.
    static dvec3 discNormal(const Galaxy& galaxy, const StarId& id);
    // The radius of its horizon.
    static double radiusKm(const StarSystem& system) { return system.star.radius * kSolarRadiusKm; }

    // Each frame. Inside the danger radius the ship drifts inwards, at most at half the speed of light,
    // so full thrust still escapes. Inside kCaptureRadius it is lost: it spirals down to the horizon and
    // leaves through a wormhole.
    HoleStep update(double dt, const HoleSituation& at);
    // The white of the wormhole fades once the ship is through.
    void fade(double dt);
    // The ship is no longer near the hole (the system is left): no pull, no fall.
    void release() { falling_ = danger_ = false; }
    // Whatever was going on stops (a game is loaded).
    void reset() {
        release();
        flash_ = 0;
    }

    bool falling() const { return falling_; }
    bool danger() const { return danger_; }       // in the pull of the hole, not yet falling
    double fallTime() const { return fallTime_; }
    double flash() const { return flash_; }        // 0..1: the white of the wormhole
    // Speed of the falling ship, as a fraction of c, past the observers at rest where it is (0 when not
    // falling).
    double fallSpeed(const dvec3& sysKm, double radiusKm) const;

private:
    WormholeExit exit(const HoleSituation& at, Quat& rot) const;

    bool falling_ = false, danger_ = false;
    double fallTime_ = 0, fallStartRs_ = 0, flash_ = 0;
};

}  // namespace wx
