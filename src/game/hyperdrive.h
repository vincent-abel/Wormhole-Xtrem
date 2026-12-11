// The hyperdrive: jumps between the stars and to other galaxies. A jump moves the ship along a fixed
// vector, slowly at both ends and enormously fast in the middle. It goes through four phases: the
// drive charges (the ship turns towards the jump), the ship enters the tunnel, cruises in it, and
// leaves it.
//
// The drive keeps its own state, and it alone accepts or refuses a jump. What it needs of the game
// comes in two ways: the ship's situation, given with each call (DriveSituation), and a few requests
// and reports (DriveHost). Working out where a target is, and generating the galaxy a jump goes to,
// stay with the game.
#pragma once

#include <algorithm>
#include <limits>
#include <optional>
#include <string>

#include "audio/synth.h"
#include "core/math.h"
#include "galaxy/universe.h"

namespace wx {

enum class Drive { Normal, Charging, Hyper };

inline constexpr double kChargeSeconds = 1.5;
// Entering and leaving hyperspace: how long the window on the tunnel, or on normal space at its end,
// takes to sweep over the view.
inline constexpr double kEnterSeconds = 0.9, kExitSeconds = 1.1;

// The ship, as the drive needs to know it.
struct DriveSituation {
    Quat rot;                  // its attitude
    bool falling = false;      // captured by a black hole: the drives are dead
    bool steering = false;     // the pilot is touching the controls, which cancels a charge
    double fuel = std::numeric_limits<double>::infinity();   // in the tank; a jump that costs more is refused
};

// Where a jump asked by the pilot goes, as the game works it out from the target.
struct JumpAim {
    dvec3 toLy;                // from the ship to the point aimed at
    double stopLy = 0;         // the jump ends this far short of it (0: on it)
    double closeLy = 0;        // nearer than this the ship is already there (at least 1.05 stopLy)
    std::string label;         // what the instruments call the jump
    std::optional<GalaxyDesc> galaxy;   // the target is another galaxy
    double fuel = 0;           // what it costs, burnt when the charge ends
    double chargeSeconds = kChargeSeconds;
    int facingCity = -1;       // a planet whose city the ship comes out looking at, or -1
};

enum class JumpVerdict {
    Accepted,
    Busy,          // a jump is already charging or under way
    DrivesDead,    // captured by a black hole
    Arrived,       // the ship is already there
    NoFuel,        // the tank holds too little
};

// What the drive asks of the game, and what it tells it.
class DriveHost {
public:
    virtual void loadGalaxy(const GalaxyDesc& desc) = 0;   // start generating the galaxy a jump goes to
    virtual void forgetGalaxy() = 0;   // the jump ended before its mid-course: that galaxy is not wanted any more
    // At mid-course, make that galaxy the current one; false while it is still being generated. The
    // game re-expresses the drive in the new frame (Hyperdrive::changeFrame) before it returns.
    virtual bool enterGalaxy() = 0;
    virtual void move(const dvec3& ly) = 0;                 // move the ship
    virtual void burn(double fuel) = 0;                     // the jump begins: its fuel is spent
    virtual void turn(const Quat& rot) = 0;                 // turn it, while the drive charges
    virtual void arrived(int facingCity) = 0;               // the jump has ended (facingCity: as aimed)
    virtual void sound(Sound sound) = 0;

protected:
    ~DriveHost() = default;
};

class Hyperdrive {
public:
    explicit Hyperdrive(DriveHost& host) : host_(host) {}

    // A jump the pilot asks for: to a target, ahead by the free-jump distance, or by a set vector.
    // It charges first, and touching the controls while it does cancels it.
    JumpVerdict jump(const DriveSituation& at, const JumpAim& aim);
    // A wormhole throws the ship along a vector: no charge, no refusal, and it cannot be aborted.
    JumpVerdict wormhole(const dvec3& vectorLy, const std::string& label, const std::optional<GalaxyDesc>& galaxy);
    // While the drive charges: the point aimed at has moved (a city turning with its planet).
    void aimAgain(const dvec3& vectorLy) { vector_ = vectorLy; }

    void update(double dt, const DriveSituation& at);

    void abort();       // drop out of hyperspace where the ship is; a wormhole cannot be left
    // Back to normal space at once, forgetting where the jump went (the ship captured, or left on foot,
    // or a saved game loaded).
    void halt();
    // The galaxy has changed: the jump's vector is re-expressed in the new one, and a jump to it is there.
    void changeFrame(const GalaxyDesc& from, const GalaxyDesc& to);

    // The free jump, straight ahead when there is no target, in steps of ten.
    double freeJumpLy() const { return freeJumpLy_; }
    void jumpFurther() { freeJumpLy_ = std::min(freeJumpLy_ * 10.0, 100000.0); }
    void jumpNearer() { freeJumpLy_ = std::max(freeJumpLy_ / 10.0, 0.001); }

    // What is shown.
    Drive phase() const { return phase_; }
    const std::string& label() const { return label_; }
    bool forced() const { return forced_; }                 // the jump under way is a wormhole
    const std::optional<GalaxyDesc>& destinationGalaxy() const { return galaxy_; }   // until the frame is switched
    double chargeSeconds() const { return chargeSeconds_; } // of the jump under way
    double duration() const { return duration_; }           // of the tunnel, in seconds
    double progress() const;                                // 0..1 of the charge, or of the tunnel
    std::optional<double> entering() const;                 // 0..1 through the way into the tunnel
    std::optional<double> leaving() const;                  // 0..1 through the way out

private:
    void engage(const dvec3& vectorLy, const std::string& label, bool forced);

    DriveHost& host_;
    Drive phase_ = Drive::Normal;
    double time_ = 0;              // seconds into the charge, or into the tunnel
    double duration_ = 0;          // of the tunnel
    double fuel_ = 0;              // what the jump under way costs
    double chargeSeconds_ = kChargeSeconds;
    double done_ = 0;              // 0..1 of the vector travelled
    dvec3 vector_;                 // light-years, from the ship's position when the jump was armed
    std::string label_;
    bool forced_ = false;
    std::optional<GalaxyDesc> galaxy_;
    int facingCity_ = -1;
    double freeJumpLy_ = 100.0;
};

}  // namespace wx
