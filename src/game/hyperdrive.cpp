// The hyperdrive (game/hyperdrive.h).
#include "game/hyperdrive.h"

#include <cmath>

namespace wx {

JumpVerdict Hyperdrive::jump(const DriveSituation& at, const JumpAim& aim) {
    if (phase_ != Drive::Normal) return JumpVerdict::Busy;
    if (at.falling) return JumpVerdict::DrivesDead;
    const double dist = length(aim.toLy);
    if (dist <= std::max(aim.stopLy * 1.05, aim.closeLy)) return JumpVerdict::Arrived;
    if (aim.fuel > at.fuel) return JumpVerdict::NoFuel;
    galaxy_ = aim.galaxy;
    if (galaxy_) host_.loadGalaxy(*galaxy_);
    engage(aim.stopLy > 0 ? aim.toLy / dist * (dist - aim.stopLy) : aim.toLy, aim.label, false);
    facingCity_ = aim.facingCity;
    fuel_ = aim.fuel;
    chargeSeconds_ = aim.chargeSeconds;
    return JumpVerdict::Accepted;
}

JumpVerdict Hyperdrive::wormhole(const dvec3& vectorLy, const std::string& label, const std::optional<GalaxyDesc>& galaxy) {
    if (length(vectorLy) <= 0) return JumpVerdict::Arrived;
    halt();   // a jump that was charging gives way
    galaxy_ = galaxy;
    if (galaxy_) host_.loadGalaxy(*galaxy_);
    engage(vectorLy, label, true);
    return JumpVerdict::Accepted;
}

void Hyperdrive::engage(const dvec3& vectorLy, const std::string& label, bool forced) {
    vector_ = vectorLy;
    label_ = label;
    facingCity_ = -1;
    fuel_ = 0;
    chargeSeconds_ = kChargeSeconds;
    done_ = 0;
    time_ = 0;
    forced_ = forced;
    // A jump lasts at least 12.5 s, even between two planets of a system: about one second to enter the
    // tunnel, one to leave it, and more than 10 s inside. It lasts longer with the distance: about 15 s
    // to a nearby star, 25 s across a galaxy, 31 s to another galaxy.
    duration_ = clampd(12.5 + 2.8 * std::log10(1.0 + length(vectorLy)), 12.5, 31.5);
    phase_ = forced ? Drive::Hyper : Drive::Charging;
    if (forced) host_.sound(Sound::GateTravel);
}

void Hyperdrive::update(double dt, const DriveSituation& at) {
    if (phase_ == Drive::Hyper) {
        double next = time_ + dt;
        // A jump to another galaxy changes frame at mid-course, and waits there, in the tunnel, until
        // the destination has been generated.
        if (galaxy_ && next >= 0.5 * duration_ && !host_.enterGalaxy()) next = 0.5 * duration_;
        time_ = next;
        const double u = std::min(time_ / duration_, 1.0);
        const double eased = u * u * u * (u * (u * 6.0 - 15.0) + 10.0);
        host_.move(vector_ * (eased - done_));
        done_ = eased;
        if (u >= 1.0) {
            phase_ = Drive::Normal;
            forced_ = false;
            host_.sound(Sound::JumpEnd);
            const int city = facingCity_;
            facingCity_ = -1;
            host_.arrived(city);
        }
    } else if (at.falling) {
        // Captured by a black hole: the drive is dead.
    } else if (phase_ == Drive::Charging && at.steering) {
        halt();   // touching the controls cancels the jump
    } else if (phase_ == Drive::Charging) {
        time_ += dt;
        const Basis b = basisFromQuat(at.rot);
        const dvec3 fwd = normalize(b.fwd + (normalize(vector_) - b.fwd) * std::min(1.0, 5.0 * dt));
        host_.turn(quatLookAt(fwd, b.up));
        if (time_ >= chargeSeconds_) {
            phase_ = Drive::Hyper;
            time_ = 0;
            if (fuel_ > 0) host_.burn(fuel_);
            host_.sound(Sound::JumpStart);
        }
    }
}

void Hyperdrive::abort() {
    if (phase_ == Drive::Normal || forced_) return;
    halt();
}

void Hyperdrive::halt() {
    phase_ = Drive::Normal;
    forced_ = false;
    if (!galaxy_) return;
    // Or the next jump, even to a nearby star, would change galaxy at mid-course.
    galaxy_.reset();
    host_.forgetGalaxy();
}

void Hyperdrive::changeFrame(const GalaxyDesc& from, const GalaxyDesc& to) {
    vector_ = Universe::convertDirection(from, to, vector_);
    galaxy_.reset();
}

double Hyperdrive::progress() const {
    switch (phase_) {
        case Drive::Charging: return time_ / chargeSeconds_;
        case Drive::Hyper: return time_ / duration_;
        case Drive::Normal: break;
    }
    return 0.0;
}

std::optional<double> Hyperdrive::entering() const {
    if (phase_ != Drive::Hyper || time_ >= kEnterSeconds) return std::nullopt;
    return time_ / kEnterSeconds;
}

std::optional<double> Hyperdrive::leaving() const {
    const double left = duration_ - time_;
    if (phase_ != Drive::Hyper || time_ < kEnterSeconds || left >= kExitSeconds) return std::nullopt;
    return 1.0 - left / kExitSeconds;
}

}  // namespace wx
